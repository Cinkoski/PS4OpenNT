/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hardware-backed OpenGL 2D/1D/3D/Cube Textures, Renderbuffers,
 *              FBOs, PixelStore/PBO transfers, and sDMA0/GFX7 glBlitFramebuffer
 *              acceleration for WineD3D (DirectDraw, D3D7/8/9/10/11) and GL 3.2/3.3.
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include <windows.h>
#include <intsafe.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ps4/ps4gfx7_mip.h>
#include "ps4ogl_fbo.h"
#include "ps4ogl_gl3.h"

#ifndef STATUS_DEVICE_NOT_READY
#define STATUS_DEVICE_NOT_READY ((LONG)0xC00000A3L)
#endif

#ifndef GL_READ_ONLY
#define GL_READ_ONLY 0x88B8
#endif
#ifndef GL_RGB8
#define GL_RGB8 0x8051
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_RGB5_A1
#define GL_RGB5_A1 0x8057
#endif
#ifndef GL_RGBA4
#define GL_RGBA4 0x8056
#endif
#ifndef GL_RGB565
#define GL_RGB565 0x8D62
#endif
#ifndef GL_R16
#define GL_R16 0x822A
#endif
#ifndef GL_RG16
#define GL_RG16 0x822C
#endif
#ifndef GL_RGBA16
#define GL_RGBA16 0x805B
#endif
#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_RG32F
#define GL_RG32F 0x8230
#endif
#ifndef GL_STENCIL_INDEX8
#define GL_STENCIL_INDEX8 0x8D48
#endif
#ifndef GL_STENCIL_INDEX16
#define GL_STENCIL_INDEX16 0x8D49
#endif
#ifndef GL_TEXTURE_1D
#define GL_TEXTURE_1D 0x0DE0
#endif
#ifndef GL_TEXTURE_CUBE_MAP_ARRAY
#define GL_TEXTURE_CUBE_MAP_ARRAY 0x9009
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_LAYERED
#define GL_FRAMEBUFFER_ATTACHMENT_LAYERED 0x8DA7
#endif
#ifndef GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS
#define GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS 0x8DA8
#endif
#ifndef GL_TEXTURE_RECTANGLE
#define GL_TEXTURE_RECTANGLE 0x84F5
#endif
#ifndef GL_TEXTURE_BINDING_1D
#define GL_TEXTURE_BINDING_1D 0x8068
#endif
#ifndef GL_TEXTURE_BINDING_3D
#define GL_TEXTURE_BINDING_3D 0x806A
#endif
#ifndef GL_TEXTURE_BINDING_CUBE_MAP
#define GL_TEXTURE_BINDING_CUBE_MAP 0x8514
#endif
#ifndef GL_TEXTURE_BINDING_1D_ARRAY
#define GL_TEXTURE_BINDING_1D_ARRAY 0x8C1C
#endif
#ifndef GL_TEXTURE_BINDING_2D_ARRAY
#define GL_TEXTURE_BINDING_2D_ARRAY 0x8C1D
#endif
#ifndef GL_TEXTURE_BINDING_RECTANGLE
#define GL_TEXTURE_BINDING_RECTANGLE 0x84F6
#endif
#ifndef GL_TEXTURE_BINDING_BUFFER
#define GL_TEXTURE_BINDING_BUFFER 0x8C2C
#endif
#ifndef GL_TEXTURE_BINDING_2D_MULTISAMPLE
#define GL_TEXTURE_BINDING_2D_MULTISAMPLE 0x9104
#endif
#ifndef GL_TEXTURE_WIDTH
#define GL_TEXTURE_WIDTH 0x1000
#endif
#ifndef GL_TEXTURE_HEIGHT
#define GL_TEXTURE_HEIGHT 0x1001
#endif
#ifndef GL_TEXTURE_DEPTH
#define GL_TEXTURE_DEPTH 0x8071
#endif
#ifndef GL_PROXY_TEXTURE_3D
#define GL_PROXY_TEXTURE_3D 0x8070
#endif
#ifndef GL_PROXY_TEXTURE_CUBE_MAP
#define GL_PROXY_TEXTURE_CUBE_MAP 0x851B
#endif
#ifndef GL_PROXY_TEXTURE_1D_ARRAY
#define GL_PROXY_TEXTURE_1D_ARRAY 0x8C19
#endif
#ifndef GL_PROXY_TEXTURE_2D_ARRAY
#define GL_PROXY_TEXTURE_2D_ARRAY 0x8C1B
#endif
#ifndef GL_TEXTURE_INTERNAL_FORMAT
#define GL_TEXTURE_INTERNAL_FORMAT 0x1003
#endif
#ifndef GL_TEXTURE_RED_SIZE
#define GL_TEXTURE_RED_SIZE 0x805C
#endif
#ifndef GL_TEXTURE_GREEN_SIZE
#define GL_TEXTURE_GREEN_SIZE 0x805D
#endif
#ifndef GL_TEXTURE_BLUE_SIZE
#define GL_TEXTURE_BLUE_SIZE 0x805E
#endif
#ifndef GL_TEXTURE_ALPHA_SIZE
#define GL_TEXTURE_ALPHA_SIZE 0x805F
#endif
#ifndef GL_TEXTURE_DEPTH_SIZE
#define GL_TEXTURE_DEPTH_SIZE 0x884A
#endif
#ifndef GL_TEXTURE_STENCIL_SIZE
#define GL_TEXTURE_STENCIL_SIZE 0x88F1
#endif
#ifndef GL_TEXTURE_COMPRESSED
#define GL_TEXTURE_COMPRESSED 0x86A1
#endif
#ifndef GL_TEXTURE_COMPRESSED_IMAGE_SIZE
#define GL_TEXTURE_COMPRESSED_IMAGE_SIZE 0x86A0
#endif
#ifndef GL_TEXTURE_MIN_LOD
#define GL_TEXTURE_MIN_LOD 0x813A
#endif
#ifndef GL_TEXTURE_MAX_LOD
#define GL_TEXTURE_MAX_LOD 0x813B
#endif
#ifndef GL_TEXTURE_LOD_BIAS
#define GL_TEXTURE_LOD_BIAS 0x8501
#endif
#ifndef GL_TEXTURE_BORDER_COLOR
#define GL_TEXTURE_BORDER_COLOR 0x1004
#endif
#ifndef GL_TEXTURE_SRGB_DECODE_EXT
#define GL_TEXTURE_SRGB_DECODE_EXT 0x8A48
#endif
#ifndef GL_DECODE_EXT
#define GL_DECODE_EXT 0x8A49
#endif
#ifndef GL_GENERATE_MIPMAP
#define GL_GENERATE_MIPMAP 0x8191
#endif
#ifndef GL_FRAMEBUFFER_DEFAULT
#define GL_FRAMEBUFFER_DEFAULT 0x8218
#endif
#ifndef GL_LINEAR_MIPMAP_NEAREST
#define GL_LINEAR_MIPMAP_NEAREST 0x2701
#endif
#ifndef GL_NEAREST_MIPMAP_NEAREST
#define GL_NEAREST_MIPMAP_NEAREST 0x2700
#endif
#ifndef GL_NEAREST_MIPMAP_LINEAR
#define GL_NEAREST_MIPMAP_LINEAR 0x2702
#endif
#ifndef GL_LINEAR_MIPMAP_LINEAR
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#endif
#ifndef GL_SRGB
#define GL_SRGB 0x8C40
#endif
#ifndef GL_FLOAT
#define GL_FLOAT 0x1406
#endif
#ifndef GL_UNPACK_ROW_LENGTH
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#endif
#ifndef GL_UNPACK_SKIP_ROWS
#define GL_UNPACK_SKIP_ROWS 0x0CF3
#endif
#ifndef GL_UNPACK_SKIP_PIXELS
#define GL_UNPACK_SKIP_PIXELS 0x0CF4
#endif
#ifndef GL_UNPACK_ALIGNMENT
#define GL_UNPACK_ALIGNMENT 0x0CF5
#endif
#ifndef GL_UNPACK_IMAGE_HEIGHT
#define GL_UNPACK_IMAGE_HEIGHT 0x806E
#endif
#ifndef GL_UNPACK_SKIP_IMAGES
#define GL_UNPACK_SKIP_IMAGES 0x806D
#endif
#ifndef GL_PACK_ROW_LENGTH
#define GL_PACK_ROW_LENGTH 0x0D02
#endif
#ifndef GL_PACK_SKIP_ROWS
#define GL_PACK_SKIP_ROWS 0x0D03
#endif
#ifndef GL_PACK_SKIP_PIXELS
#define GL_PACK_SKIP_PIXELS 0x0D04
#endif
#ifndef GL_PACK_ALIGNMENT
#define GL_PACK_ALIGNMENT 0x0D05
#endif
#ifndef GL_PACK_IMAGE_HEIGHT
#define GL_PACK_IMAGE_HEIGHT 0x806C
#endif
#ifndef GL_PACK_SKIP_IMAGES
#define GL_PACK_SKIP_IMAGES 0x806B
#endif
#ifndef GL_DRAW_BUFFER0
#define GL_DRAW_BUFFER0 0x8825
#endif
#ifndef GL_MAX_DRAW_BUFFERS
#define GL_MAX_DRAW_BUFFERS 0x8824
#endif
#ifndef GL_DEPTH_BUFFER_BIT
#define GL_DEPTH_BUFFER_BIT 0x00000100
#endif
#ifndef GL_STENCIL_BUFFER_BIT
#define GL_STENCIL_BUFFER_BIT 0x00000400
#endif
#ifndef GL_COLOR_BUFFER_BIT
#define GL_COLOR_BUFFER_BIT 0x00004000
#endif
#ifndef GL_COLOR
#define GL_COLOR 0x1800
#endif
#ifndef GL_DEPTH
#define GL_DEPTH 0x1801
#endif
#ifndef GL_STENCIL
#define GL_STENCIL 0x1802
#endif
#ifndef GL_DEPTH_STENCIL
#define GL_DEPTH_STENCIL 0x84F9
#endif
#ifndef GL_UNSIGNED_INT_10_10_10_2
#define GL_UNSIGNED_INT_10_10_10_2 0x8036
#endif
#ifndef GL_UNSIGNED_INT_2_10_10_10_REV
#define GL_UNSIGNED_INT_2_10_10_10_REV 0x8368
#endif
#ifndef GL_UNSIGNED_INT_5_9_9_9_REV
#define GL_UNSIGNED_INT_5_9_9_9_REV 0x8C3E
#endif
#ifndef GL_UNSIGNED_INT_10F_11F_11F_REV
#define GL_UNSIGNED_INT_10F_11F_11F_REV 0x8C3B
#endif
#ifndef GL_FLOAT_32_UNSIGNED_INT_24_8_REV
#define GL_FLOAT_32_UNSIGNED_INT_24_8_REV 0x8DAD
#endif
#ifndef GL_R11F_G11F_B10F
#define GL_R11F_G11F_B10F 0x8C3A
#endif
#ifndef GL_RGB9_E5
#define GL_RGB9_E5 0x8C3D
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT1_EXT 0x83F1
#endif
#ifndef GL_COMPRESSED_RGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGB_S3TC_DXT1_EXT 0x83F0
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT3_EXT 0x83F2
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif
#ifndef GL_COMPRESSED_SRGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_SRGB_S3TC_DXT1_EXT 0x8C4C
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT 0x8C4D
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT 0x8C4E
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT 0x8C4F
#endif
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER 0x8D94
#endif
#ifndef GL_RG_INTEGER
#define GL_RG_INTEGER 0x8228
#endif
#ifndef GL_RGB_INTEGER
#define GL_RGB_INTEGER 0x8D98
#endif
#ifndef GL_RGBA_INTEGER
#define GL_RGBA_INTEGER 0x8D99
#endif
#ifndef GL_BGRA_INTEGER
#define GL_BGRA_INTEGER 0x8D9B
#endif
#ifndef GL_R8UI
#define GL_R8UI 0x8232
#endif
#ifndef GL_R16UI
#define GL_R16UI 0x8234
#endif
#ifndef GL_R32UI
#define GL_R32UI 0x8236
#endif
#ifndef GL_RGBA8UI
#define GL_RGBA8UI 0x8D7C
#endif
#ifndef GL_RGBA16UI
#define GL_RGBA16UI 0x8D76
#endif
#ifndef GL_RGBA32UI
#define GL_RGBA32UI 0x8D70
#endif
#ifndef GL_R8_SNORM
#define GL_R8_SNORM 0x8F94
#endif
#ifndef GL_RG8_SNORM
#define GL_RG8_SNORM 0x8F95
#endif
#ifndef GL_RGBA8_SNORM
#define GL_RGBA8_SNORM 0x8F97
#endif
#ifndef GL_RGB4
#define GL_RGB4 0x804F
#endif
#ifndef GL_RGB5
#define GL_RGB5 0x8050
#endif
#ifndef GL_RGB16
#define GL_RGB16 0x8054
#endif
#ifndef GL_RGBA2
#define GL_RGBA2 0x8055
#endif
#ifndef GL_ALPHA8
#define GL_ALPHA8 0x803C
#endif
#ifndef GL_LUMINANCE8
#define GL_LUMINANCE8 0x8040
#endif
#ifndef GL_LUMINANCE8_ALPHA8
#define GL_LUMINANCE8_ALPHA8 0x8045
#endif
#ifndef GL_STENCIL_INDEX1
#define GL_STENCIL_INDEX1 0x8D46
#endif
#ifndef GL_STENCIL_INDEX4
#define GL_STENCIL_INDEX4 0x8D47
#endif
#ifndef GL_COMPRESSED_RED_RGTC1
#define GL_COMPRESSED_RED_RGTC1 0x8DBB
#endif
#ifndef GL_COMPRESSED_SIGNED_RED_RGTC1
#define GL_COMPRESSED_SIGNED_RED_RGTC1 0x8DBC
#endif
#ifndef GL_COMPRESSED_RG_RGTC2
#define GL_COMPRESSED_RG_RGTC2 0x8DBD
#endif
#ifndef GL_COMPRESSED_SIGNED_RG_RGTC2
#define GL_COMPRESSED_SIGNED_RG_RGTC2 0x8DBE
#endif
#ifndef GL_COMPRESSED_RGBA_BPTC_UNORM
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM
#define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM 0x8E8D
#endif
#ifndef GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT
#define GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT 0x8E8E
#endif
#ifndef GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT
#define GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT 0x8E8F
#endif
#ifndef GL_ACTIVE_TEXTURE
#define GL_ACTIVE_TEXTURE 0x84E0
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_DRAW_BUFFER
#define GL_DRAW_BUFFER 0x0C01
#endif
#ifndef GL_READ_BUFFER
#define GL_READ_BUFFER 0x0C02
#endif

#define PS4OGL_FBO_MAX_TEXTURES      16384u
#define PS4OGL_FBO_MAX_RENDERBUFFERS 2048u
#define PS4OGL_FBO_MAX_FRAMEBUFFERS  1024u
#define PS4OGL_FBO_MAX_DIM           8192u
#define PS4OGL_FBO_MIP_LEVELS          14u
#define PS4OGL_FBO_MAX_SAMPLES        0

typedef struct _PS4OGL_BUFFER_TEXTURE_FORMAT
{
    GLenum InternalFormat;
    PS4_3D_FORMAT HwFormat;
    ULONG Channels;
    ULONG ComponentBytes;
    GLenum ComponentType;
} PS4OGL_BUFFER_TEXTURE_FORMAT;

typedef struct _PS4OGL_BUFFER_TEXTURE
{
    struct _PS4OGL_GL3_BUFFER *Buffer;
    const PS4OGL_BUFFER_TEXTURE_FORMAT *Format;
} PS4OGL_BUFFER_TEXTURE;

static const PS4OGL_BUFFER_TEXTURE_FORMAT Ps4FboBufferFormats[] =
{
    { GL_R8,      PS4_3D_FMT_R8_UNORM,               1, 1, GL_UNSIGNED_NORMALIZED },
    { GL_R16,     PS4_3D_FMT_R16_UNORM,              1, 2, GL_UNSIGNED_NORMALIZED },
    { GL_R16F,    PS4_3D_FMT_R16_FLOAT,              1, 2, GL_FLOAT },
    { GL_R32F,    PS4_3D_FMT_R32_FLOAT,              1, 4, GL_FLOAT },
    { GL_R8I,     PS4_3D_FMT_R8_SINT,                1, 1, GL_INT },
    { GL_R16I,    PS4_3D_FMT_R16_SINT,               1, 2, GL_INT },
    { GL_R32I,    PS4_3D_FMT_R32_SINT,               1, 4, GL_INT },
    { GL_R8UI,    PS4_3D_FMT_R8_UINT,                1, 1, GL_UNSIGNED_INT },
    { GL_R16UI,   PS4_3D_FMT_R16_UINT,               1, 2, GL_UNSIGNED_INT },
    { GL_R32UI,   PS4_3D_FMT_R32_UINT,               1, 4, GL_UNSIGNED_INT },
    { GL_RG8,     PS4_3D_FMT_R8G8_UNORM,             2, 1, GL_UNSIGNED_NORMALIZED },
    { GL_RG16,    PS4_3D_FMT_R16G16_UNORM,           2, 2, GL_UNSIGNED_NORMALIZED },
    { GL_RG16F,   PS4_3D_FMT_R16G16_FLOAT,           2, 2, GL_FLOAT },
    { GL_RG32F,   PS4_3D_FMT_R32G32_FLOAT,           2, 4, GL_FLOAT },
    { GL_RG8I,    PS4_3D_FMT_R8G8_SINT,              2, 1, GL_INT },
    { GL_RG16I,   PS4_3D_FMT_R16G16_SINT,            2, 2, GL_INT },
    { GL_RG32I,   PS4_3D_FMT_R32G32_SINT,            2, 4, GL_INT },
    { GL_RG8UI,   PS4_3D_FMT_R8G8_UINT,              2, 1, GL_UNSIGNED_INT },
    { GL_RG16UI,  PS4_3D_FMT_R16G16_UINT,            2, 2, GL_UNSIGNED_INT },
    { GL_RG32UI,  PS4_3D_FMT_R32G32_UINT,            2, 4, GL_UNSIGNED_INT },
    { GL_RGBA8,   PS4_3D_FMT_R8G8B8A8_UNORM,         4, 1, GL_UNSIGNED_NORMALIZED },
    { GL_RGBA16,  PS4_3D_FMT_R16G16B16A16_UNORM,     4, 2, GL_UNSIGNED_NORMALIZED },
    { GL_RGBA16F, PS4_3D_FMT_R16G16B16A16_FLOAT,     4, 2, GL_FLOAT },
    { GL_RGBA32F, PS4_3D_FMT_R32G32B32A32_FLOAT,     4, 4, GL_FLOAT },
    { GL_RGBA8I,  PS4_3D_FMT_R8G8B8A8_SINT,          4, 1, GL_INT },
    { GL_RGBA16I, PS4_3D_FMT_R16G16B16A16_SINT,      4, 2, GL_INT },
    { GL_RGBA32I, PS4_3D_FMT_R32G32B32A32_SINT,      4, 4, GL_INT },
    { GL_RGBA8UI, PS4_3D_FMT_R8G8B8A8_UINT,          4, 1, GL_UNSIGNED_INT },
    { GL_RGBA16UI, PS4_3D_FMT_R16G16B16A16_UINT,     4, 2, GL_UNSIGNED_INT },
    { GL_RGBA32UI, PS4_3D_FMT_R32G32B32A32_UINT,     4, 4, GL_UNSIGNED_INT }
};

static ULONG
Ps4FboBufferTextureWidth(SIZE_T Bytes, const PS4OGL_BUFFER_TEXTURE_FORMAT *Format)
{
    SIZE_T Texels = Bytes / (Format->Channels * Format->ComponentBytes);
    return Texels > PS4OGL_MAX_TEXTURE_BUFFER_SIZE
        ? PS4OGL_MAX_TEXTURE_BUFFER_SIZE : (ULONG)Texels;
}

/* =========================================================================
 * Backing Surface (VRAM / GTT BO or CPU fallback)
 * ========================================================================= */

typedef struct _PS4OGL_SURFACE_STORAGE
{
    ULONG      BoHandle;
    ULONG      BoDomain;
    PVOID      MappedVa;       /* Non-NULL when GTT BO is mapped zero-copy */
    ULONGLONG  BoBytes;
    ULONG     *CpuFallback;    /* Used only if KMT unavailable */
    ULONG      Width;
    ULONG      Height;
    ULONG      Depth;
    ULONG      PitchPixels;    /* 64-pixel aligned */
    GLenum     InternalFormat;
    BOOL       IsDepthStencil;
    ULONGLONG  LastFence;
    ULONG      LastFenceRing;
    BOOL       PendingClear;
    ULONG      PendingClearArgb;
    BOOL       InMipSnapshot;
} PS4OGL_SURFACE_STORAGE, *PPS4OGL_SURFACE_STORAGE;

typedef struct _PS4OGL_MIP_SNAPSHOT
{
    PS4OGL_SURFACE_STORAGE Storage;
    GLint BaseLevel;
    ULONG Levels;
} PS4OGL_MIP_SNAPSHOT;

#define PS4OGL_CUBE_FACES 6u
#define PS4OGL_FBO_STAGING_SLOTS 3u

typedef struct _PS4OGL_FBO_STAGING_SLOT
{
    PS4KMT_BO Bo;
    PVOID     Va;
    ULONGLONG Size;
    ULONGLONG LastFence;
    ULONG     LastFenceRing;
} PS4OGL_FBO_STAGING_SLOT, *PPS4OGL_FBO_STAGING_SLOT;

typedef struct _PS4OGL_TEXTURE_OBJ
{
    GLuint                  Id;
    BOOL                    Used;
    BOOL                    EverBound;
    BOOL                    NameDeleted;
    ULONG                   RetainCount;
    GLenum                  Target;
    GLenum                  MinFilter;
    GLenum                  MagFilter;
    GLenum                  WrapS;
    GLenum                  WrapT;
    GLenum                  WrapR;
    GLint                   BaseLevel;
    GLint                   MaxLevel;
    GLint                   Swizzle[4];
    GLenum                  CompareMode;
    GLenum                  CompareFunc;
    GLfloat                 MinLod;
    GLfloat                 MaxLod;
    GLfloat                 LodBias;
    GLfloat                 MaxAniso;
    GLfloat                 BorderColor[4];
    GLint                   SrgbDecode;
    GLboolean               GenerateMipmap;
    BOOL                    Immutable;
    BOOL                    DefiningImmutable;
    GLsizei                 ImmutableLevels;
    GLenum                  ImmutableFormat;
    PS4OGL_BUFFER_TEXTURE   BufferTexture;
    PS4OGL_SURFACE_STORAGE  Level0;
    PS4OGL_SURFACE_STORAGE *Mips; /* Levels 1 and up, six images per cube level */
    PS4OGL_MIP_SNAPSHOT    *MipSnapshot;
    /* Optional cube faces 1..5 (face 0 uses Level0) */
    PS4OGL_SURFACE_STORAGE *CubeFaces;
} PS4OGL_TEXTURE_OBJ, *PPS4OGL_TEXTURE_OBJ;

typedef struct _PS4OGL_RENDERBUFFER_OBJ
{
    GLuint                 Id;
    BOOL                   Used;
    BOOL                   EverBound;
    BOOL                   NameDeleted;
    ULONG                  RetainCount;
    PS4OGL_SURFACE_STORAGE Storage;
} PS4OGL_RENDERBUFFER_OBJ, *PPS4OGL_RENDERBUFFER_OBJ;

typedef struct _PS4OGL_FBO_ATTACH
{
    GLenum ObjectType; /* GL_NONE, GL_TEXTURE, GL_RENDERBUFFER */
    GLuint ObjectName;
    ULONG  ObjectSlot; /* 1-based slot in the share group, retained independently of its name */
    GLenum Textarget;
    GLint  Level;
    GLint  Layer;
} PS4OGL_FBO_ATTACH, *PPS4OGL_FBO_ATTACH;

typedef struct _PS4OGL_FRAMEBUFFER_OBJ
{
    GLuint            Id;
    BOOL              Used;
    BOOL              EverBound;
    PS4OGL_FBO_ATTACH Color[PS4OGL_FBO_MAX_COLOR_ATTACH];
    PS4OGL_FBO_ATTACH Depth;
    PS4OGL_FBO_ATTACH Stencil;
    GLenum            DrawBuffers[PS4OGL_FBO_MAX_COLOR_ATTACH];
    GLsizei           DrawBufferCount;
    GLenum            ReadBuffer;
} PS4OGL_FRAMEBUFFER_OBJ, *PPS4OGL_FRAMEBUFFER_OBJ;

typedef enum _PS4OGL_TEXTURE_BINDING
{
    Ps4FboTex1D,
    Ps4FboTex2D,
    Ps4FboTex3D,
    Ps4FboTexCube,
    Ps4FboTex1DArray,
    Ps4FboTex2DArray,
    Ps4FboTexRect,
    Ps4FboTexBuffer,
    Ps4FboTex2DMs,
    Ps4FboTex2DMsArray,
    Ps4FboTextureBindingCount
} PS4OGL_TEXTURE_BINDING;

typedef struct _PS4OGL_PROXY_IMAGE
{
    ULONG Width, Height, Depth;
    GLenum InternalFormat;
} PS4OGL_PROXY_IMAGE;

typedef struct _PS4OGL_FBO_SHARE_GROUP
{
    PS4OGL_FBO_HOST          Host;
    CRITICAL_SECTION        ObjectsLock;

    PS4OGL_TEXTURE_OBJ      *Textures;
    ULONG                    TextureCap;
    GLuint                   NextTexId;
    PS4OGL_SURFACE_STORAGE   IncompleteMip;

    PS4OGL_RENDERBUFFER_OBJ *Renderbuffers;
    ULONG                    RenderbufferCap;
    GLuint                   NextRboId;
} PS4OGL_FBO_SHARE_GROUP;

typedef struct _PS4OGL_FBO_STATE
{
    PS4OGL_FBO_HOST          Host;
    PPS4OGL_FBO_SHARE_GROUP  Share;
    BOOL                     CoreProfile;
    BOOL                     DoubleBuffered;

    PS4OGL_FRAMEBUFFER_OBJ  *Framebuffers;
    ULONG                    FramebufferCap;
    GLuint                   NextFboId;

    GLuint                   DrawFbo;
    GLuint                   ReadFbo;
    PPS4OGL_RENDERBUFFER_OBJ BoundRbo;
    ULONG                    ActiveTexUnit;
    PPS4OGL_TEXTURE_OBJ      TextureUnits[PS4OGL_MAX_COMBINED_TEX_UNITS][Ps4FboTextureBindingCount];
    PS4OGL_BUFFER_TEXTURE    DefaultBufferTexture;

    GLenum                   DefaultDrawBuffers[PS4OGL_FBO_MAX_COLOR_ATTACH];
    GLenum                   DefaultReadBuffer;

    /* PixelStore state */
    GLint                    UnpackAlignment;
    GLint                    UnpackRowLength;
    GLint                    UnpackSkipPixels;
    GLint                    UnpackSkipRows;
    GLint                    UnpackImageHeight;
    GLint                    UnpackSkipImages;
    BOOL                     UnpackSwapBytes;
    GLint                    PackAlignment;
    GLint                    PackRowLength;
    GLint                    PackSkipPixels;
    GLint                    PackSkipRows;
    GLint                    PackImageHeight;
    GLint                    PackSkipImages;
    BOOL                     PackSwapBytes;

    /* 3-slot ring of mapped GTT staging BOs for pipelined sDMA0 VRAM transfers */
    PS4OGL_FBO_STAGING_SLOT  StagingRing[PS4OGL_FBO_STAGING_SLOTS];
    ULONG                    StagingRingNext;
    BOOL                     StagingMapFailed;

    /* Proxy image metadata (for WineD3D format/size probing) */
    ULONG                    ProxyWidth;
    ULONG                    ProxyHeight;
    ULONG                    ProxyDepth;
    GLenum                   ProxyInternalFormat;
    PS4OGL_PROXY_IMAGE       Proxy2D[PS4OGL_FBO_MIP_LEVELS];
    PS4OGL_PROXY_IMAGE       Proxy1D[PS4OGL_FBO_MIP_LEVELS];
    PS4OGL_PROXY_IMAGE       ProxyVolume[2][PS4OGL_FBO_MIP_LEVELS];
    PS4OGL_PROXY_IMAGE       Proxy1DArray[PS4OGL_FBO_MIP_LEVELS];
    PS4OGL_PROXY_IMAGE       ProxyCube[PS4OGL_FBO_MIP_LEVELS];
} PS4OGL_FBO_STATE;

/* =========================================================================
 * Helpers: Alignment, Format Classification, Synchronization, Surface Alloc
 * ========================================================================= */

static __inline ULONG
Ps4FboAlignPitch(ULONG Width)
{
    ULONG P = (Width == 0u) ? 64u : ((Width + 63u) & ~63u);
    if (P < 64u)
        P = 64u;
    return P;
}

static __inline UCHAR
Ps4FboClampU8(float V)
{
    if (V <= 0.0f) return 0;
    if (V >= 1.0f) return 255;
    return (UCHAR)(V * 255.0f + 0.5f);
}

static UCHAR
Ps4FboLinearToSrgbU8(GLfloat Value)
{
    if (!(Value > 0.0f))
        return 0u;
    if (Value >= 1.0f)
        return 255u;
    return Ps4FboClampU8(Value <= 0.0031308f ? 12.92f * Value
        : (GLfloat)(1.055 * pow(Value, 1.0 / 2.4) - 0.055));
}

static double
Ps4FboSrgbU8ToLinear(ULONG Value)
{
    double Normalized = Value / 255.0;
    return Normalized <= 0.04045 ? Normalized / 12.92
        : pow((Normalized + 0.055) / 1.055, 2.4);
}

ULONG
Ps4OglFboEncodeClearSrgb(ULONG Argb, const GLfloat Linear[4])
{
    return (Argb & 0xFF000000u) |
           ((ULONG)Ps4FboLinearToSrgbU8(Linear[0]) << 16) |
           ((ULONG)Ps4FboLinearToSrgbU8(Linear[1]) << 8) |
           (ULONG)Ps4FboLinearToSrgbU8(Linear[2]);
}

static float
Ps4FboHalfToFloat(USHORT H)
{
    ULONG Sign = ((ULONG)(H & 0x8000u)) << 16;
    ULONG Exp = (H >> 10) & 0x1Fu;
    ULONG Mant = H & 0x03FFu;
    ULONG Bits;
    float Out;

    if (Exp == 0u)
    {
        if (Mant == 0u)
        {
            Bits = Sign;
        }
        else
        {
            Exp = 127u - 14u;
            while ((Mant & 0x0400u) == 0u)
            {
                Mant <<= 1;
                Exp--;
            }
            Mant &= 0x03FFu;
            Bits = Sign | (Exp << 23) | (Mant << 13);
        }
    }
    else if (Exp == 31u)
    {
        Bits = Sign | 0x7F800000u | (Mant << 13);
    }
    else
    {
        Bits = Sign | ((Exp + (127u - 15u)) << 23) | (Mant << 13);
    }
    memcpy(&Out, &Bits, sizeof(Out));
    return Out;
}

USHORT
Ps4FboFloatToHalf(float F)
{
    ULONG Bits;
    ULONG Sign;
    ULONG Shift;
    INT Exp;
    ULONG Mant;

    memcpy(&Bits, &F, sizeof(Bits));
    Sign = (Bits >> 16) & 0x8000u;
    Exp = (INT)((Bits >> 23) & 0xFFu) - 127 + 15;
    Mant = Bits & 0x007FFFFFu;

    if (Exp == 143 && Mant != 0u)
        return (USHORT)(Sign | 0x7E00u | (Mant >> 13));
    if (Exp < -10)
        return (USHORT)Sign;
    if (Exp >= 31)
        return (USHORT)(Sign | 0x7C00u);

    Shift = 13u;
    if (Exp <= 0)
    {
        Shift += (ULONG)(1 - Exp);
        Mant |= 0x00800000u;
        Exp = 0;
    }
    /* Round to nearest, ties to even; carry into the exponent for the next binade. */
    Mant += ((1u << (Shift - 1u)) - 1u) + ((Mant >> Shift) & 1u);
    return (USHORT)(Sign | (((ULONG)Exp << 10) + (Mant >> Shift)));
}

ULONG
Ps4OglFboFloatFormat(GLenum InternalFormat, PULONG TexelWords)
{
    ULONG Format = PS4_3D_FMT_UNKNOWN, Words = 1u;

    /* Every color texel is a whole number of 32-bit words; all other color formats use BGRA8. */
    switch (InternalFormat)
    {
        case GL_R16F: /* Widened: there is no 16-bit texel storage. */
        case GL_R32F: Format = PS4_3D_FMT_R32_FLOAT; break;
        case GL_RG16F: Format = PS4_3D_FMT_R16G16_FLOAT; break;
        case GL_R11F_G11F_B10F: Format = PS4_3D_FMT_R11G11B10_FLOAT; break;
        case GL_RG32F: Format = PS4_3D_FMT_R32G32_FLOAT; Words = 2u; break;
        case GL_RGB16F: /* Alpha is kept at one by every writer. */
        case GL_RGBA16F: Format = PS4_3D_FMT_R16G16B16A16_FLOAT; Words = 2u; break;
        case GL_RGB32F:
        case GL_RGBA32F: Format = PS4_3D_FMT_R32G32B32A32_FLOAT; Words = 4u; break;
        default: break;
    }
    if (TexelWords)
        *TexelWords = Words;
    return Format;
}

static ULONG
Ps4FboTexelWords(GLenum InternalFormat)
{
    ULONG Words;
    Ps4OglFboFloatFormat(InternalFormat, &Words);
    return Words;
}

static VOID
Ps4FboDecodeFloatRow(GLenum InternalFormat, const ULONG *Src, GLfloat *Rgba, ULONG Count)
{
    ULONG Words, Format = Ps4OglFboFloatFormat(InternalFormat, &Words), C;

    for (; Count != 0u; --Count, Src += Words, Rgba += 4)
    {
        Rgba[0] = Rgba[1] = Rgba[2] = 0.0f;
        Rgba[3] = 1.0f;
        if (Format == PS4_3D_FMT_R11G11B10_FLOAT)
        {
            Rgba[0] = Ps4FboHalfToFloat((USHORT)((Src[0] & 0x7FFu) << 4));
            Rgba[1] = Ps4FboHalfToFloat((USHORT)(((Src[0] >> 11) & 0x7FFu) << 4));
            Rgba[2] = Ps4FboHalfToFloat((USHORT)((Src[0] >> 22) << 5));
        }
        else if (Format == PS4_3D_FMT_R16G16_FLOAT || Format == PS4_3D_FMT_R16G16B16A16_FLOAT)
        {
            for (C = 0u; C < Words * 2u; ++C)
                Rgba[C] = Ps4FboHalfToFloat((USHORT)(Src[C / 2u] >> ((C & 1u) * 16u)));
        }
        else
            memcpy(Rgba, Src, Words * sizeof(*Src));
        if (InternalFormat == GL_RGB16F || InternalFormat == GL_RGB32F)
            Rgba[3] = 1.0f;
    }
}

static ULONG
Ps4FboPackMiniFloat(GLfloat Value, ULONG DropBits)
{
    ULONG Half = Ps4FboFloatToHalf(Value);
    ULONG Infinity = 0x7C00u >> DropBits;

    if ((Half & 0x7FFFu) > 0x7C00u)
        return Infinity | 1u;
    if ((Half & 0x8000u) != 0u)
        return 0u;
    if (Half == 0x7C00u)
        return Infinity;
    /* Finite values saturate at the largest finite encoding. */
    return min((Half + (1u << (DropBits - 1u))) >> DropBits, Infinity - 1u);
}

static VOID
Ps4FboEncodeFloatRow(GLenum InternalFormat, const GLfloat *Rgba, ULONG *Dst, ULONG Count)
{
    ULONG Words, Format = Ps4OglFboFloatFormat(InternalFormat, &Words), C;
    BOOL Opaque = InternalFormat == GL_RGB16F || InternalFormat == GL_RGB32F;

    for (; Count != 0u; --Count, Dst += Words, Rgba += 4)
    {
        GLfloat Texel[4] = {Rgba[0], Rgba[1], Rgba[2], Opaque ? 1.0f : Rgba[3]};
        if (Format == PS4_3D_FMT_R11G11B10_FLOAT)
        {
            Dst[0] = Ps4FboPackMiniFloat(Texel[0], 4u) | (Ps4FboPackMiniFloat(Texel[1], 4u) << 11) |
                     (Ps4FboPackMiniFloat(Texel[2], 5u) << 22);
        }
        else if (Format == PS4_3D_FMT_R16G16_FLOAT || Format == PS4_3D_FMT_R16G16B16A16_FLOAT)
        {
            for (C = 0u; C < Words; ++C)
                Dst[C] = Ps4FboFloatToHalf(Texel[C * 2u]) |
                         ((ULONG)Ps4FboFloatToHalf(Texel[C * 2u + 1u]) << 16);
        }
        else
            memcpy(Dst, Texel, Words * sizeof(*Dst));
    }
}

static BOOL
Ps4FboIsDepthOrStencilFormat(GLenum Fmt)
{
    switch (Fmt)
    {
        case GL_DEPTH_COMPONENT:
        case GL_DEPTH_COMPONENT16:
        case GL_DEPTH_COMPONENT24:
        case GL_DEPTH_COMPONENT32:
        case GL_DEPTH_COMPONENT32F:
        case GL_DEPTH_STENCIL:
        case GL_DEPTH24_STENCIL8:
        case GL_DEPTH32F_STENCIL8:
        case GL_STENCIL_INDEX:
        case GL_STENCIL_INDEX1:
        case GL_STENCIL_INDEX4:
        case GL_STENCIL_INDEX8:
        case GL_STENCIL_INDEX16:
            return TRUE;
        default:
            return FALSE;
    }
}

static BOOL
Ps4FboIsCompressedFormat(GLenum Fmt)
{
    switch (Fmt)
    {
        case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
        case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT:
        case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT:
        case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT:
        case GL_COMPRESSED_SRGB_S3TC_DXT1_EXT:
        case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT:
        case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT:
        case GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT:
        case GL_COMPRESSED_RED_RGTC1:
        case GL_COMPRESSED_SIGNED_RED_RGTC1:
        case GL_COMPRESSED_RG_RGTC2:
        case GL_COMPRESSED_SIGNED_RG_RGTC2:
        case GL_COMPRESSED_RGBA_BPTC_UNORM:
        case GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM:
        case 0x84ED: /* GL_COMPRESSED_ALPHA */
        case 0x84EE: /* GL_COMPRESSED_LUMINANCE */
        case 0x84EF: /* GL_COMPRESSED_LUMINANCE_ALPHA */
        case 0x84F0: /* GL_COMPRESSED_INTENSITY */
        case 0x84F1: /* GL_COMPRESSED_RGB */
        case 0x84F2: /* GL_COMPRESSED_RGBA */
        case 0x8225: /* GL_COMPRESSED_RED */
        case 0x8226: /* GL_COMPRESSED_RG */
        case 0x8C48: /* GL_COMPRESSED_SRGB */
        case 0x8C49: /* GL_COMPRESSED_SRGB_ALPHA */
            return TRUE;
        default:
            return FALSE;
    }
}

static BOOL
Ps4FboIsSupportedColorFboFormat(GLenum Fmt)
{
    switch (Fmt)
    {
        case 1:
        case 2:
        case 3:
        case 4:
        case GL_RGBA:
        case GL_RGBA8:
        case GL_RGB:
        case GL_RGB8:
        case GL_BGRA:
        case GL_BGR:
        case GL_SRGB:
        case GL_SRGB8:
        case GL_SRGB8_ALPHA8:
        case GL_RGB5_A1:
        case GL_RGBA4:
        case GL_RGB5:
        case GL_RGB565:
        case GL_RGB4:
        case GL_RGBA2:
        case GL_RED:
        case GL_R8:
        case GL_RG:
        case GL_RG8:
        case GL_R16:
        case GL_RG16:
        case GL_RGB16:
        case GL_RGBA16:
        case GL_RGB10_A2:
        case GL_R16F:
        case GL_RG16F:
        case GL_RGB16F:
        case GL_RGBA16F:
        case GL_R32F:
        case GL_RG32F:
        case GL_RGB32F:
        case GL_RGBA32F:
        case GL_R11F_G11F_B10F:
        case GL_ALPHA:
        case GL_ALPHA8:
        case GL_LUMINANCE:
        case GL_LUMINANCE8:
        case GL_LUMINANCE_ALPHA:
        case GL_LUMINANCE8_ALPHA8:
            return TRUE;
        default:
            return FALSE;
    }
}

BOOL
Ps4OglFboIsSrgbFormat(GLenum Fmt)
{
    return Fmt == GL_SRGB || Fmt == GL_SRGB8 || Fmt == GL_SRGB_ALPHA || Fmt == GL_SRGB8_ALPHA8;
}

static BOOL
Ps4FboHasAlphaChannel(GLenum Fmt)
{
    switch (Fmt)
    {
        case GL_RGB:
        case GL_RGB8:
        case GL_BGR:
        case GL_SRGB:
        case GL_SRGB8:
        case GL_RGB4:
        case GL_RGB5:
        case GL_RGB565:
        case GL_RGB16:
        case GL_RGB16F:
        case GL_RGB32F:
        case GL_R11F_G11F_B10F:
        case GL_RGB9_E5:
        case GL_RED:
        case GL_R8:
        case GL_R16:
        case GL_R16F:
        case GL_R32F:
        case GL_R8_SNORM:
        case GL_R8UI:
        case GL_R16UI:
        case GL_R32UI:
        case GL_RG:
        case GL_RG8:
        case GL_RG16:
        case GL_RG16F:
        case GL_RG32F:
        case GL_RG8_SNORM:
        case GL_LUMINANCE:
        case GL_LUMINANCE8:
        case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
        case GL_COMPRESSED_SRGB_S3TC_DXT1_EXT:
        case 1:
        case 3:
            return FALSE;
        default:
            return !Ps4FboIsDepthOrStencilFormat(Fmt);
    }
}

static VOID
Ps4FboGetFormatChannelBits(
    GLenum Fmt,
    GLint *R,
    GLint *G,
    GLint *B,
    GLint *A,
    GLint *D,
    GLint *S)
{
    *R = *G = *B = *A = *D = *S = 0;
    switch (Fmt)
    {
        case GL_DEPTH_COMPONENT16:
            *D = 16; return;
        case GL_DEPTH_COMPONENT:
        case GL_DEPTH_COMPONENT24:
            *D = 24; return;
        case GL_DEPTH_COMPONENT32:
        case GL_DEPTH_COMPONENT32F:
            *D = 32; return;
        case GL_DEPTH_STENCIL:
        case GL_DEPTH24_STENCIL8:
            *D = 24; *S = 8; return;
        case GL_DEPTH32F_STENCIL8:
            *D = 32; *S = 8; return;
        case GL_STENCIL_INDEX1:
            *S = 1; return;
        case GL_STENCIL_INDEX4:
            *S = 4; return;
        case GL_STENCIL_INDEX:
        case GL_STENCIL_INDEX8:
            *S = 8; return;
        case GL_STENCIL_INDEX16:
            *S = 16; return;
        case GL_RED:
        case GL_R8:
        case GL_R8_SNORM:
        case GL_R8UI:
            *R = 8; return;
        case GL_R16:
        case GL_R16F:
        case GL_R16UI:
            *R = 16; return;
        case GL_R32F:
        case GL_R32UI:
            *R = 32; return;
        case GL_RG:
        case GL_RG8:
        case GL_RG8_SNORM:
            *R = 8; *G = 8; return;
        case GL_RG16:
        case GL_RG16F:
            *R = 16; *G = 16; return;
        case GL_RG32F:
            *R = 32; *G = 32; return;
        case GL_RGB4:
            *R = 4; *G = 4; *B = 4; return;
        case GL_RGB5:
            *R = 5; *G = 5; *B = 5; return;
        case GL_RGB565:
            *R = 5; *G = 6; *B = 5; return;
        case GL_RGBA2:
            *R = 2; *G = 2; *B = 2; *A = 2; return;
        case GL_RGB5_A1:
            *R = 5; *G = 5; *B = 5; *A = 1; return;
        case GL_RGBA4:
            *R = 4; *G = 4; *B = 4; *A = 4; return;
        case GL_RGB10_A2:
            *R = 10; *G = 10; *B = 10; *A = 2; return;
        case GL_R11F_G11F_B10F:
            *R = 11; *G = 11; *B = 10; return;
        case GL_RGB:
        case GL_RGB8:
        case GL_BGR:
        case GL_SRGB:
        case GL_SRGB8:
        case 3:
            *R = 8; *G = 8; *B = 8; return;
        case GL_RGB16:
        case GL_RGB16F:
            *R = 16; *G = 16; *B = 16; return;
        case GL_RGB32F:
            *R = 32; *G = 32; *B = 32; return;
        case GL_ALPHA:
        case GL_ALPHA8:
            *A = 8; return;
        case GL_LUMINANCE:
        case GL_LUMINANCE8:
        case 1:
            *R = 8; *G = 8; *B = 8; return;
        case GL_LUMINANCE_ALPHA:
        case GL_LUMINANCE8_ALPHA8:
        case 2:
            *R = 8; *G = 8; *B = 8; *A = 8; return;
        case GL_RGBA16:
        case GL_RGBA16F:
        case GL_RGBA16UI:
            *R = 16; *G = 16; *B = 16; *A = 16; return;
        case GL_RGBA32F:
        case GL_RGBA32UI:
            *R = 32; *G = 32; *B = 32; *A = 32; return;
        default:
            *R = 8; *G = 8; *B = 8; *A = 8; return;
    }
}

static VOID
Ps4FboGetColorReadMask(GLenum Format, ULONG *Mask, ULONG *Fill)
{
    GLint R, G, B, A, D, Stencil;
    BOOL HasAlpha = Ps4FboHasAlphaChannel(Format);

    Ps4FboGetFormatChannelBits(Format, &R, &G, &B, &A, &D, &Stencil);
    *Mask = (R ? 0x00FF0000u : 0u) | (G ? 0x0000FF00u : 0u) |
            (B ? 0x000000FFu : 0u) | (HasAlpha ? 0xFF000000u : 0u);
    *Fill = HasAlpha ? 0u : 0xFF000000u;
}

static VOID
Ps4FboMaskColorRow(ULONG *Dst, const ULONG *Src, ULONG Width, ULONG Mask, ULONG Fill)
{
    ULONG Col;
    for (Col = 0u; Col < Width; ++Col)
        Dst[Col] = (Src[Col] & Mask) | Fill;
}

static PPS4KMT_DEVICE
Ps4FboGetKmt(PPS4OGL_FBO_STATE State)
{
    if (!State || !State->Host.GetKmtDevice)
        return NULL;
    return State->Host.GetKmtDevice(State->Host.Context);
}

static BOOL
Ps4FboSatisfyServerSync(PPS4OGL_FBO_STATE State)
{
    return State != NULL &&
           (State->Host.SatisfyServerSync == NULL ||
            State->Host.SatisfyServerSync(State->Host.Context));
}

static VOID
Ps4FboRecordFence(PPS4OGL_FBO_STATE State, ULONGLONG Fence, ULONG Ring)
{
    if (State->Host.RecordFence && Fence != 0ULL)
        State->Host.RecordFence(State->Host.Context, Fence, Ring);
}

static LONG
Ps4FboBlt2d(PPS4OGL_FBO_STATE State, PPS4KMT_DEVICE Kmt, PPS4GPU_ESCAPE_BLT_2D Req)
{
    LONG Status;
    if (!Ps4FboSatisfyServerSync(State))
        return STATUS_DEVICE_NOT_READY;
    Status = Ps4KmtBlt2d(Kmt, Req);
    if (Status == 0 && !Req->WaitIdle)
        Ps4FboRecordFence(State, Req->Fence, PS4GPU_RING_SDMA0);
    return Status;
}

static BOOL
Ps4FboWaitFence(PPS4OGL_FBO_STATE State, ULONG Ring, ULONGLONG Fence)
{
    PPS4KMT_DEVICE Kmt;
    ULONGLONG Completed = 0ULL;

    if (Fence == 0ULL)
        return TRUE;

    Kmt = Ps4FboGetKmt(State);
    return Kmt && Ps4KmtWaitFence(Kmt, Ring, Fence, 2000u, &Completed) == 0 && Completed >= Fence;
}

static BOOL
Ps4FboWaitSurfaceFence(PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE S)
{
    if (!S)
        return TRUE;
    if (!Ps4FboWaitFence(State, S->LastFenceRing, S->LastFence))
        return FALSE;
    S->LastFence = 0ULL;
    return TRUE;
}

static VOID
Ps4FboFlushPendingClear(PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE S)
{
    ULONG Argb;
    PPS4KMT_DEVICE Kmt;

    if (!State || !S || !S->PendingClear)
        return;

    Argb = S->PendingClearArgb;
    S->PendingClear = FALSE;

    if (S->Width == 0u || S->Height == 0u)
        return;

    Kmt = Ps4FboGetKmt(State);
    if (S->BoHandle != 0u && Kmt)
    {
        if (!Ps4FboSatisfyServerSync(State))
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glClear sync");
            return;
        }
        PS4GPU_ESCAPE_GFX3D_CLEAR Clr;
        ZeroMemory(&Clr, sizeof(Clr));
        Clr.TargetBoHandle = S->BoHandle;
        Clr.Width = S->Width;
        Clr.Height = S->Height;
        Clr.PitchPixels = S->PitchPixels;
        Clr.ArgbColor = Argb;
        Clr.WaitIdle = 0u;
        if (Ps4KmtGfx3dClear(Kmt, &Clr) == 0)
        {
            Ps4FboRecordFence(State, Clr.Fence, PS4GPU_RING_GFX);
            S->LastFence = Clr.Fence;
            S->LastFenceRing = PS4GPU_RING_GFX;
            return;
        }
    }

    /* CPU fallback if HW clear failed or no BO */
    {
        ULONG *Base = S->MappedVa ? (ULONG *)S->MappedVa : S->CpuFallback;
        if (Base)
        {
            ULONG Row, Col;
            Ps4FboWaitSurfaceFence(State, S);
            for (Row = 0u; Row < S->Height; Row++)
            {
                ULONG *Dst = Base + (SIZE_T)Row * S->PitchPixels;
                for (Col = 0u; Col < S->Width; Col++)
                    Dst[Col] = Argb;
            }
        }
    }
}

static BOOL
Ps4FboWaitStagingSlot(PPS4OGL_FBO_STATE State, PPS4OGL_FBO_STAGING_SLOT Slot)
{
    if (!State || !Slot)
        return TRUE;
    if (!Ps4FboWaitFence(State, Slot->LastFenceRing, Slot->LastFence))
        return FALSE;
    Slot->LastFence = 0ULL;
    return TRUE;
}

static VOID
Ps4FboDestroyStagingSlot(PPS4OGL_FBO_STATE State, PPS4OGL_FBO_STAGING_SLOT Slot)
{
    PPS4KMT_DEVICE Kmt;

    if (!State || !Slot || Slot->Bo.Handle == 0u)
        return;

    Ps4FboWaitStagingSlot(State, Slot);
    Kmt = Ps4FboGetKmt(State);
    if (Kmt)
    {
        if (Slot->Va != NULL)
            Ps4KmtBoUnmap(Kmt, Slot->Bo.Handle);
        Ps4KmtBoDestroy(Kmt, Slot->Bo.Handle);
    }
    ZeroMemory(Slot, sizeof(*Slot));
}

static VOID
Ps4FboDestroyStagingRing(PPS4OGL_FBO_STATE State)
{
    ULONG i;

    if (!State)
        return;
    for (i = 0u; i < PS4OGL_FBO_STAGING_SLOTS; i++)
        Ps4FboDestroyStagingSlot(State, &State->StagingRing[i]);
    State->StagingRingNext = 0u;
}

static PPS4OGL_FBO_STAGING_SLOT
Ps4FboAcquireStagingSlot(
    PPS4OGL_FBO_STATE State,
    PPS4KMT_DEVICE Kmt,
    ULONGLONG NeededBytes)
{
    PPS4OGL_FBO_STAGING_SLOT Slot;
    ULONGLONG AllocBytes;
    PS4KMT_BO NewBo;
    PVOID Va = NULL;
    ULONGLONG MappedSz = 0ULL;

    if (!State || !Kmt || NeededBytes == 0ULL || State->StagingMapFailed)
        return NULL;

    Slot = &State->StagingRing[State->StagingRingNext];
    State->StagingRingNext = (State->StagingRingNext + 1u) % PS4OGL_FBO_STAGING_SLOTS;

    if (!Ps4FboWaitStagingSlot(State, Slot))
        return NULL;

    if (Slot->Bo.Handle != 0u && Slot->Va != NULL && Slot->Size >= NeededBytes)
        return Slot;

    AllocBytes = (NeededBytes + 65535ULL) & ~65535ULL;
    if (AllocBytes < 65536ULL)
        AllocBytes = 65536ULL;

    Ps4FboDestroyStagingSlot(State, Slot);

    ZeroMemory(&NewBo, sizeof(NewBo));
    if (Ps4KmtBoCreate(Kmt, AllocBytes, 4096ULL,
                       PS4GPU_BO_DOMAIN_GTT, PS4GPU_BO_FLAG_CPU_ACCESS, &NewBo) != 0 ||
        NewBo.Handle == 0u)
    {
        return NULL;
    }

    if (Ps4KmtBoMap(Kmt, NewBo.Handle, &Va, &MappedSz) != 0 ||
        Va == NULL || MappedSz < NeededBytes)
    {
        if (Va != NULL)
            Ps4KmtBoUnmap(Kmt, NewBo.Handle);
        Ps4KmtBoDestroy(Kmt, NewBo.Handle);
        State->StagingMapFailed = TRUE;
        return NULL;
    }

    Slot->Bo = NewBo;
    Slot->Va = Va;
    Slot->Size = MappedSz;
    Slot->LastFence = 0ULL;
    Slot->LastFenceRing = 0u;
    return Slot;
}

static VOID
Ps4FboFreeStorage(PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE S)
{
    PPS4KMT_DEVICE Kmt;

    if (!S)
        return;

    if (S->BoHandle != 0u)
    {
        Ps4FboWaitSurfaceFence(State, S);
        Kmt = Ps4FboGetKmt(State);
        if (Kmt)
        {
            if (S->MappedVa != NULL)
            {
                Ps4KmtBoUnmap(Kmt, S->BoHandle);
                S->MappedVa = NULL;
            }
            Ps4KmtBoDestroy(Kmt, S->BoHandle);
        }
        S->BoHandle = 0u;
    }

    if (S->CpuFallback != NULL)
    {
        HeapFree(GetProcessHeap(), 0, S->CpuFallback);
        S->CpuFallback = NULL;
    }

    S->BoBytes = 0ULL;
    S->Width = 0u;
    S->Height = 0u;
    S->Depth = 0u;
    S->PitchPixels = 0u;
    S->LastFence = 0ULL;
    S->PendingClear = FALSE;
    S->PendingClearArgb = 0u;
    S->InMipSnapshot = FALSE;
}

static BOOL
Ps4FboAllocStorage(
    PPS4OGL_FBO_STATE State,
    PPS4OGL_SURFACE_STORAGE S,
    ULONG Width,
    ULONG Height,
    ULONG Depth,
    GLenum InternalFormat,
    BOOL PreferGtt)
{
    ULONG Pitch;
    ULONGLONG NeededBytes;
    PPS4KMT_DEVICE Kmt;
    BOOL IsDs;

    if (!S || Width == 0u || Height == 0u || Width > PS4OGL_FBO_MAX_DIM || Height > PS4OGL_FBO_MAX_DIM)
        return FALSE;

    if (Depth == 0u)
        Depth = 1u;

    IsDs = Ps4FboIsDepthOrStencilFormat(InternalFormat);
    Pitch = Ps4FboAlignPitch(Width);
    if (IsDs)
    {
        NeededBytes = Ps4OglStencilPlaneOffset(Pitch, Height) +
                      (ULONGLONG)Pitch * ((Height + 7ULL) & ~7ULL);
    }
    else
    {
        /* Keep tightly spaced layers for texture fetch, with padding after the last RTV slice. */
        NeededBytes = (ULONGLONG)Pitch * ((ULONGLONG)Height * (Depth - 1u) + ((Height + 7u) & ~7u)) *
                      sizeof(ULONG) * Ps4FboTexelWords(InternalFormat);
    }
    if (NeededBytes > (SIZE_T)-1)
        return FALSE;
    if (NeededBytes < 4096ULL)
        NeededBytes = 4096ULL;

    /* Reuse existing BO/metadata if dimensions, pitch, and depth/color kind already match */
    if ((IsDs || S->BoHandle != 0u || S->CpuFallback != NULL) &&
        S->IsDepthStencil == IsDs &&
        S->Width == Width && S->Height == Height && S->PitchPixels == Pitch &&
        (S->BoBytes >= NeededBytes) &&
        (!IsDs || S->BoHandle != 0u || Ps4FboGetKmt(State) == NULL))
    {
        if (S->BoHandle != 0u)
            Ps4FboWaitSurfaceFence(State, S);
        S->Depth = Depth;
        S->InternalFormat = InternalFormat;
        S->PendingClear = FALSE;
        S->PendingClearArgb = 0u;
        S->InMipSnapshot = FALSE;
        return TRUE;
    }

    Ps4FboFreeStorage(State, S);

    S->Width = Width;
    S->Height = Height;
    S->Depth = Depth;
    S->PitchPixels = Pitch;
    S->InternalFormat = InternalFormat;
    S->IsDepthStencil = IsDs;
    S->BoBytes = NeededBytes;

    /* Depth/stencil surfaces: allocate real GPU BO when KMT is available (for HW DSV),
     * falling back to metadata-only when KMT is unavailable or VRAM/GTT exhausted. */
    if (IsDs)
    {
        Kmt = Ps4FboGetKmt(State);
        if (Kmt)
        {
            PS4KMT_BO Bo;
            ULONG Flags = PS4GPU_BO_FLAG_ZERO_INIT | PS4GPU_BO_FLAG_CPU_ACCESS;
            LONG Status;

            ZeroMemory(&Bo, sizeof(Bo));
            Status = Ps4KmtBoCreate(Kmt, NeededBytes, 4096ULL, PS4GPU_BO_DOMAIN_VRAM, Flags, &Bo);
            if (Status != 0 || Bo.Handle == 0u)
            {
                ZeroMemory(&Bo, sizeof(Bo));
                Status = Ps4KmtBoCreate(Kmt, NeededBytes, 4096ULL, PS4GPU_BO_DOMAIN_GTT, Flags, &Bo);
            }
            if (Status == 0 && Bo.Handle != 0u)
            {
                S->BoHandle = Bo.Handle;
                S->BoDomain = Bo.Domain;
                S->BoBytes = (Bo.ActualSize >= NeededBytes) ? Bo.ActualSize : NeededBytes;
            }
        }
        return TRUE;
    }

    Kmt = Ps4FboGetKmt(State);
    if (Kmt)
    {
        PS4KMT_BO Bo;
        ULONG FirstDomain = PreferGtt ? PS4GPU_BO_DOMAIN_GTT : PS4GPU_BO_DOMAIN_VRAM;
        ULONG SecondDomain = PreferGtt ? PS4GPU_BO_DOMAIN_VRAM : PS4GPU_BO_DOMAIN_GTT;
        ULONG Flags = PS4GPU_BO_FLAG_CPU_ACCESS | PS4GPU_BO_FLAG_ZERO_INIT;
        LONG Status;

        ZeroMemory(&Bo, sizeof(Bo));
        Status = Ps4KmtBoCreate(Kmt, NeededBytes, 4096ULL, FirstDomain, Flags, &Bo);
        if (Status != 0 || Bo.Handle == 0u)
        {
            ZeroMemory(&Bo, sizeof(Bo));
            Status = Ps4KmtBoCreate(Kmt, NeededBytes, 4096ULL, SecondDomain, Flags, &Bo);
        }

        if (Status == 0 && Bo.Handle != 0u)
        {
            S->BoHandle = Bo.Handle;
            S->BoDomain = Bo.Domain;
            S->BoBytes = (Bo.ActualSize >= NeededBytes) ? Bo.ActualSize : NeededBytes;
            if (Bo.Domain == PS4GPU_BO_DOMAIN_GTT)
            {
                PVOID Va = NULL;
                ULONGLONG MappedSz = 0ULL;
                if (Ps4KmtBoMap(Kmt, Bo.Handle, &Va, &MappedSz) == 0 &&
                    Va != NULL && MappedSz >= NeededBytes)
                {
                    S->MappedVa = Va;
                }
            }
            return TRUE;
        }
    }

    S->CpuFallback = (ULONG *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)NeededBytes);
    return (S->CpuFallback != NULL);
}

static BOOL
Ps4FboReadStorageRect(
    PPS4OGL_FBO_STATE State,
    PPS4OGL_SURFACE_STORAGE S,
    ULONG BaseRow,
    ULONG X,
    ULONG Y,
    ULONG W,
    ULONG H,
    ULONG *DstPixels,
    ULONG DstStrideWords)
{
    ULONG Row, Words, PitchWords;
    PPS4KMT_DEVICE Kmt;

    if (!S || !DstPixels || W == 0u || H == 0u)
        return FALSE;
    if (X + W > S->Width || Y + H > S->Height)
        return FALSE;
    Y += BaseRow;
    Words = Ps4FboTexelWords(S->InternalFormat);
    PitchWords = S->PitchPixels * Words;
    X *= Words;
    W *= Words;

    Ps4FboFlushPendingClear(State, S);

    if (S->MappedVa != NULL)
    {
        const ULONG *Src = (const ULONG *)S->MappedVa;
        if (!Ps4FboWaitSurfaceFence(State, S))
            return FALSE;
        for (Row = 0u; Row < H; Row++)
        {
            memcpy(DstPixels + (SIZE_T)Row * DstStrideWords,
                   Src + (SIZE_T)(Y + Row) * PitchWords + X,
                   (SIZE_T)W * 4u);
        }
        return TRUE;
    }

    if (S->BoHandle != 0u)
    {
        ULONG StagingPitch = Ps4FboAlignPitch(W);
        ULONGLONG StagingBytes = (ULONGLONG)StagingPitch * (ULONGLONG)H * 4ULL;
        PPS4OGL_FBO_STAGING_SLOT StageSlot;

        Kmt = Ps4FboGetKmt(State);
        if (!Kmt)
            return FALSE;

        /* Fast path: sDMA0 COPY_2D from VRAM BO into mapped GTT staging ring slot
         * (KMD orders GFX7->sDMA0 on GPU via POLL_REG_MEM). */
        StageSlot = Ps4FboAcquireStagingSlot(State, Kmt, StagingBytes);
        if (StageSlot != NULL)
        {
            PS4GPU_ESCAPE_BLT_2D Blt;
            ZeroMemory(&Blt, sizeof(Blt));
            Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
            Blt.DstBoHandle = StageSlot->Bo.Handle;
            Blt.SrcBoHandle = S->BoHandle;
            Blt.DstPitchBytes = StagingPitch * 4u;
            Blt.SrcPitchBytes = PitchWords * 4u;
            Blt.DstX = 0u;
            Blt.DstY = 0u;
            Blt.SrcX = X;
            Blt.SrcY = Y;
            Blt.Width = W;
            Blt.Height = H;
            Blt.BytesPerPixel = 4u;
            Blt.WaitIdle = 1u;
            if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
            {
                const ULONG *Src = (const ULONG *)StageSlot->Va;
                if (S->LastFenceRing == PS4GPU_RING_SDMA0)
                    S->LastFence = 0ULL;
                StageSlot->LastFence = 0ULL;
                for (Row = 0u; Row < H; Row++)
                {
                    memcpy(DstPixels + (SIZE_T)Row * DstStrideWords,
                           Src + (SIZE_T)Row * StagingPitch,
                           (SIZE_T)W * 4u);
                }
                return TRUE;
            }
        }

        if (!Ps4FboWaitSurfaceFence(State, S))
            return FALSE;

        /* Fallback: Ps4KmtBoRead */
        if (X == 0u && W == PitchWords && (ULONGLONG)H * PitchWords * 4ULL <= PS4GPU_BO_RW_LARGE_MAX_BYTES)
        {
            ULONG TotalBytes = H * PitchWords * 4u;
            if (DstStrideWords == PitchWords)
            {
                return Ps4KmtBoRead(Kmt, S->BoHandle, (ULONGLONG)Y * PitchWords * 4ULL, DstPixels, TotalBytes) == 0;
            }
        }
        {
            ULONG RowBytes = PitchWords * 4u;
            ULONG MaxChunkRows = (RowBytes > 0u) ? (PS4GPU_BO_RW_LARGE_MAX_BYTES / RowBytes) : 1u;
            if (MaxChunkRows == 0u)
                MaxChunkRows = 1u;
            if (MaxChunkRows > H)
                MaxChunkRows = H;

            if (MaxChunkRows > 1u && RowBytes <= PS4GPU_BO_RW_LARGE_MAX_BYTES)
            {
                ULONG *Chunk = (ULONG *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)MaxChunkRows * RowBytes);
                if (Chunk)
                {
                    ULONG Done = 0u;
                    BOOL Ok = TRUE;
                    while (Done < H)
                    {
                        ULONG Batch = H - Done;
                        if (Batch > MaxChunkRows)
                            Batch = MaxChunkRows;
                        if (Ps4KmtBoRead(Kmt, S->BoHandle,
                                         (ULONGLONG)(Y + Done) * RowBytes,
                                         Chunk, Batch * RowBytes) != 0)
                        {
                            Ok = FALSE;
                            break;
                        }
                        for (Row = 0u; Row < Batch; Row++)
                        {
                            memcpy(DstPixels + (SIZE_T)(Done + Row) * DstStrideWords,
                                   Chunk + (SIZE_T)Row * PitchWords + X,
                                   (SIZE_T)W * 4u);
                        }
                        Done += Batch;
                    }
                    HeapFree(GetProcessHeap(), 0, Chunk);
                    return Ok;
                }
            }

            for (Row = 0u; Row < H; Row++)
            {
                ULONGLONG Off = ((ULONGLONG)(Y + Row) * PitchWords + X) * 4ULL;
                if (Ps4KmtBoRead(Kmt, S->BoHandle, Off,
                                 DstPixels + (SIZE_T)Row * DstStrideWords, W * 4u) != 0)
                    return FALSE;
            }
            return TRUE;
        }
    }

    if (S->CpuFallback != NULL)
    {
        for (Row = 0u; Row < H; Row++)
        {
            memcpy(DstPixels + (SIZE_T)Row * DstStrideWords,
                   S->CpuFallback + (SIZE_T)(Y + Row) * PitchWords + X,
                   (SIZE_T)W * 4u);
        }
        return TRUE;
    }

    return FALSE;
}

static BOOL
Ps4FboWriteStorageRect(
    PPS4OGL_FBO_STATE State,
    PPS4OGL_SURFACE_STORAGE S,
    ULONG BaseRow,
    ULONG X,
    ULONG Y,
    ULONG W,
    ULONG H,
    const ULONG *SrcPixels,
    ULONG SrcStrideWords)
{
    ULONG Row, Words, PitchWords;
    PPS4KMT_DEVICE Kmt;

    if (!S || !SrcPixels || W == 0u || H == 0u)
        return FALSE;
    if (X + W > S->Width || Y + H > S->Height)
        return FALSE;

    S->InMipSnapshot = FALSE;
    if (S->PendingClear)
    {
        if (S->Depth <= 1u && BaseRow == 0u && X == 0u && Y == 0u && W == S->Width && H == S->Height)
            S->PendingClear = FALSE;
        else
            Ps4FboFlushPendingClear(State, S);
    }
    Y += BaseRow;
    Words = Ps4FboTexelWords(S->InternalFormat);
    PitchWords = S->PitchPixels * Words;
    X *= Words;
    W *= Words;

    if (S->MappedVa != NULL)
    {
        ULONG *Dst = (ULONG *)S->MappedVa;
        if (!Ps4FboWaitSurfaceFence(State, S))
            return FALSE;
        for (Row = 0u; Row < H; Row++)
        {
            memcpy(Dst + (SIZE_T)(Y + Row) * PitchWords + X,
                   SrcPixels + (SIZE_T)Row * SrcStrideWords,
                   (SIZE_T)W * 4u);
        }
        return TRUE;
    }

    if (S->BoHandle != 0u)
    {
        ULONG StagingPitch = Ps4FboAlignPitch(W);
        ULONGLONG StagingBytes = (ULONGLONG)StagingPitch * (ULONGLONG)H * 4ULL;
        PPS4OGL_FBO_STAGING_SLOT StageSlot;

        Kmt = Ps4FboGetKmt(State);
        if (!Kmt)
            return FALSE;

        /* Fast path: copy into mapped GTT staging ring slot + async sDMA0 COPY_2D to VRAM
         * (KMD orders GFX7->sDMA0 on GPU via POLL_REG_MEM). */
        StageSlot = Ps4FboAcquireStagingSlot(State, Kmt, StagingBytes);
        if (StageSlot != NULL)
        {
            PS4GPU_ESCAPE_BLT_2D Blt;
            ULONG *DstStage = (ULONG *)StageSlot->Va;
            for (Row = 0u; Row < H; Row++)
            {
                memcpy(DstStage + (SIZE_T)Row * StagingPitch,
                       SrcPixels + (SIZE_T)Row * SrcStrideWords,
                       (SIZE_T)W * 4u);
            }
            ZeroMemory(&Blt, sizeof(Blt));
            Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
            Blt.DstBoHandle = S->BoHandle;
            Blt.SrcBoHandle = StageSlot->Bo.Handle;
            Blt.DstPitchBytes = PitchWords * 4u;
            Blt.SrcPitchBytes = StagingPitch * 4u;
            Blt.DstX = X;
            Blt.DstY = Y;
            Blt.SrcX = 0u;
            Blt.SrcY = 0u;
            Blt.Width = W;
            Blt.Height = H;
            Blt.BytesPerPixel = 4u;
            Blt.WaitIdle = 0u;
            if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
            {
                S->LastFence = Blt.Fence;
                S->LastFenceRing = PS4GPU_RING_SDMA0;
                StageSlot->LastFence = Blt.Fence;
                StageSlot->LastFenceRing = PS4GPU_RING_SDMA0;
                return TRUE;
            }
        }

        if (!Ps4FboWaitSurfaceFence(State, S))
            return FALSE;

        /* Fallback: Ps4KmtBoWrite */
        if (X == 0u && W == S->Width * Words)
        {
            ULONG RowBytes = PitchWords * 4u;
            ULONG MaxChunkRows = (RowBytes > 0u) ? (PS4GPU_BO_RW_LARGE_MAX_BYTES / RowBytes) : 1u;
            if (MaxChunkRows > H)
                MaxChunkRows = H;
            if (MaxChunkRows > 1u && RowBytes <= PS4GPU_BO_RW_LARGE_MAX_BYTES)
            {
                ULONG *Chunk = (ULONG *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)MaxChunkRows * RowBytes);
                if (Chunk)
                {
                    ULONG Done = 0u;
                    BOOL Ok = TRUE;
                    while (Done < H)
                    {
                        ULONG Batch = H - Done;
                        if (Batch > MaxChunkRows)
                            Batch = MaxChunkRows;
                        for (Row = 0u; Row < Batch; Row++)
                        {
                            memcpy(Chunk + (SIZE_T)Row * PitchWords,
                                   SrcPixels + (SIZE_T)(Done + Row) * SrcStrideWords,
                                   (SIZE_T)W * 4u);
                        }
                        if (Ps4KmtBoWrite(Kmt, S->BoHandle,
                                          (ULONGLONG)(Y + Done) * RowBytes,
                                          Chunk, Batch * RowBytes) != 0)
                        {
                            Ok = FALSE;
                            break;
                        }
                        Done += Batch;
                    }
                    HeapFree(GetProcessHeap(), 0, Chunk);
                    return Ok;
                }
            }
        }

        for (Row = 0u; Row < H; Row++)
        {
            ULONGLONG Off = ((ULONGLONG)(Y + Row) * PitchWords + X) * 4ULL;
            if (Ps4KmtBoWrite(Kmt, S->BoHandle, Off,
                              SrcPixels + (SIZE_T)Row * SrcStrideWords, W * 4u) != 0)
                return FALSE;
        }
        return TRUE;
    }

    if (S->CpuFallback != NULL)
    {
        for (Row = 0u; Row < H; Row++)
        {
            memcpy(S->CpuFallback + (SIZE_T)(Y + Row) * PitchWords + X,
                   SrcPixels + (SIZE_T)Row * SrcStrideWords,
                   (SIZE_T)W * 4u);
        }
        return TRUE;
    }

    return FALSE;
}

/* =========================================================================
 * Object Table Management (Textures, Renderbuffers, Framebuffers)
 * ========================================================================= */

static PPS4OGL_TEXTURE_OBJ
Ps4FboFindTexLocked(PPS4OGL_FBO_STATE State, GLuint Id, BOOL CreateIfMissing)
{
    ULONG i, FreeIdx = (ULONG)-1;

    if (!State || Id == 0u)
        return NULL;

    for (i = 0u; i < State->Share->TextureCap; i++)
    {
        if (State->Share->Textures[i].Used)
        {
            if (!State->Share->Textures[i].NameDeleted && State->Share->Textures[i].Id == Id)
                return &State->Share->Textures[i];
        }
        else if (FreeIdx == (ULONG)-1)
        {
            FreeIdx = i;
        }
    }

    if (!CreateIfMissing)
        return NULL;

    if (FreeIdx == (ULONG)-1)
    {
        ULONG NewCap = (State->Share->TextureCap == 0u) ? 64u : State->Share->TextureCap * 2u;
        if (NewCap > PS4OGL_FBO_MAX_TEXTURES)
        {
            if (State->Share->TextureCap >= PS4OGL_FBO_MAX_TEXTURES)
                return NULL;
            NewCap = PS4OGL_FBO_MAX_TEXTURES;
        }
        if (!VirtualAlloc(State->Share->Textures, (SIZE_T)NewCap * sizeof(PS4OGL_TEXTURE_OBJ),
                          MEM_COMMIT, PAGE_READWRITE))
            return NULL;
        FreeIdx = State->Share->TextureCap;
        State->Share->TextureCap = NewCap;
    }

    {
        PPS4OGL_TEXTURE_OBJ T = &State->Share->Textures[FreeIdx];
        ZeroMemory(T, sizeof(*T));
        T->Id = Id;
        T->Used = TRUE;
        T->MinFilter = GL_NEAREST_MIPMAP_LINEAR;
        T->MagFilter = GL_LINEAR;
        T->WrapS = GL_REPEAT;
        T->WrapT = GL_REPEAT;
        T->WrapR = GL_REPEAT;
        T->BaseLevel = 0;
        T->MaxLevel = 1000;
        T->Swizzle[0] = GL_RED;
        T->Swizzle[1] = GL_GREEN;
        T->Swizzle[2] = GL_BLUE;
        T->Swizzle[3] = GL_ALPHA;
        T->CompareMode = GL_NONE;
        T->CompareFunc = GL_LEQUAL;
        T->MinLod = -1000.0f;
        T->MaxLod = 1000.0f;
        T->LodBias = 0.0f;
        T->MaxAniso = 1.0f;
        T->SrgbDecode = GL_DECODE_EXT;
        if (Id >= State->Share->NextTexId && Id < 0x10000000u)
            State->Share->NextTexId = Id + 1u;
        return T;
    }
}

static PPS4OGL_RENDERBUFFER_OBJ
Ps4FboFindRboLocked(PPS4OGL_FBO_STATE State, GLuint Id, BOOL CreateIfMissing)
{
    ULONG i, FreeIdx = (ULONG)-1;

    if (!State || Id == 0u)
        return NULL;

    for (i = 0u; i < State->Share->RenderbufferCap; i++)
    {
        if (State->Share->Renderbuffers[i].Used)
        {
            if (!State->Share->Renderbuffers[i].NameDeleted && State->Share->Renderbuffers[i].Id == Id)
                return &State->Share->Renderbuffers[i];
        }
        else if (FreeIdx == (ULONG)-1)
        {
            FreeIdx = i;
        }
    }

    if (!CreateIfMissing)
        return NULL;

    if (FreeIdx == (ULONG)-1)
    {
        ULONG NewCap = (State->Share->RenderbufferCap == 0u) ? 32u : State->Share->RenderbufferCap * 2u;
        if (NewCap > PS4OGL_FBO_MAX_RENDERBUFFERS)
        {
            if (State->Share->RenderbufferCap >= PS4OGL_FBO_MAX_RENDERBUFFERS)
                return NULL;
            NewCap = PS4OGL_FBO_MAX_RENDERBUFFERS;
        }
        if (!VirtualAlloc(State->Share->Renderbuffers, (SIZE_T)NewCap * sizeof(PS4OGL_RENDERBUFFER_OBJ),
                          MEM_COMMIT, PAGE_READWRITE))
            return NULL;
        FreeIdx = State->Share->RenderbufferCap;
        State->Share->RenderbufferCap = NewCap;
    }

    {
        PPS4OGL_RENDERBUFFER_OBJ R = &State->Share->Renderbuffers[FreeIdx];
        ZeroMemory(R, sizeof(*R));
        R->Id = Id;
        R->Used = TRUE;
        R->Storage.InternalFormat = GL_RGBA4;
        if (Id >= State->Share->NextRboId && Id < 0x10000000u)
            State->Share->NextRboId = Id + 1u;
        return R;
    }
}

static PPS4OGL_FRAMEBUFFER_OBJ
Ps4FboFindFbo(PPS4OGL_FBO_STATE State, GLuint Id, BOOL CreateIfMissing)
{
    ULONG i, FreeIdx = (ULONG)-1;

    if (!State || Id == 0u)
        return NULL;

    for (i = 0u; i < State->FramebufferCap; i++)
    {
        if (State->Framebuffers[i].Used)
        {
            if (State->Framebuffers[i].Id == Id)
                return &State->Framebuffers[i];
        }
        else if (FreeIdx == (ULONG)-1)
        {
            FreeIdx = i;
        }
    }

    if (!CreateIfMissing)
        return NULL;

    if (FreeIdx == (ULONG)-1)
    {
        ULONG NewCap = (State->FramebufferCap == 0u) ? 32u : State->FramebufferCap * 2u;
        PPS4OGL_FRAMEBUFFER_OBJ Grown;
        if (NewCap > PS4OGL_FBO_MAX_FRAMEBUFFERS)
        {
            if (State->FramebufferCap >= PS4OGL_FBO_MAX_FRAMEBUFFERS)
                return NULL;
            NewCap = PS4OGL_FBO_MAX_FRAMEBUFFERS;
        }
        Grown = (PPS4OGL_FRAMEBUFFER_OBJ)HeapAlloc(
            GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)NewCap * sizeof(PS4OGL_FRAMEBUFFER_OBJ));
        if (!Grown)
            return NULL;
        if (State->Framebuffers)
        {
            memcpy(Grown, State->Framebuffers, (SIZE_T)State->FramebufferCap * sizeof(PS4OGL_FRAMEBUFFER_OBJ));
            HeapFree(GetProcessHeap(), 0, State->Framebuffers);
        }
        FreeIdx = State->FramebufferCap;
        State->Framebuffers = Grown;
        State->FramebufferCap = NewCap;
    }

    {
        PPS4OGL_FRAMEBUFFER_OBJ F = &State->Framebuffers[FreeIdx];
        ZeroMemory(F, sizeof(*F));
        F->Id = Id;
        F->Used = TRUE;
        F->DrawBuffers[0] = GL_COLOR_ATTACHMENT0;
        F->DrawBufferCount = 1;
        F->ReadBuffer = GL_COLOR_ATTACHMENT0;
        if (Id >= State->NextFboId && Id < 0x10000000u)
            State->NextFboId = Id + 1u;
        return F;
    }
}

static PS4OGL_TEXTURE_BINDING
Ps4FboTextureBinding(GLenum Target)
{
    switch (Target)
    {
        case GL_TEXTURE_1D:
            return Ps4FboTex1D;
        case GL_TEXTURE_2D:
            return Ps4FboTex2D;
        case GL_TEXTURE_3D:
            return Ps4FboTex3D;
        case GL_TEXTURE_CUBE_MAP:
        case GL_TEXTURE_CUBE_MAP_POSITIVE_X:
        case GL_TEXTURE_CUBE_MAP_POSITIVE_X + 1:
        case GL_TEXTURE_CUBE_MAP_POSITIVE_X + 2:
        case GL_TEXTURE_CUBE_MAP_POSITIVE_X + 3:
        case GL_TEXTURE_CUBE_MAP_POSITIVE_X + 4:
        case GL_TEXTURE_CUBE_MAP_POSITIVE_X + 5:
            return Ps4FboTexCube;
        case GL_TEXTURE_1D_ARRAY:
            return Ps4FboTex1DArray;
        case GL_TEXTURE_2D_ARRAY:
        case GL_TEXTURE_CUBE_MAP_ARRAY:
            return Ps4FboTex2DArray;
        case GL_TEXTURE_RECTANGLE:
            return Ps4FboTexRect;
        case GL_TEXTURE_BUFFER:
            return Ps4FboTexBuffer;
        case GL_TEXTURE_2D_MULTISAMPLE:
            return Ps4FboTex2DMs;
        case GL_TEXTURE_2D_MULTISAMPLE_ARRAY:
            return Ps4FboTex2DMsArray;
        default:
            return Ps4FboTex2D;
    }
}

static BOOL
Ps4FboIsMultisampleTexture(GLenum Target)
{
    return Target == GL_TEXTURE_2D_MULTISAMPLE || Target == GL_TEXTURE_2D_MULTISAMPLE_ARRAY;
}

static BOOL
Ps4FboIsMultisampleProxy(GLenum Target)
{
    return Target == GL_PROXY_TEXTURE_2D_MULTISAMPLE || Target == GL_PROXY_TEXTURE_2D_MULTISAMPLE_ARRAY;
}

static BOOL
Ps4FboIsCubeFace(GLenum Target)
{
    return Target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && Target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z;
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboTexFaceStorage(PPS4OGL_TEXTURE_OBJ Tex, GLenum Target, BOOL AllocCubeArray)
{
    if (!Tex)
        return NULL;
    if (Ps4FboIsCubeFace(Target))
    {
        ULONG Face = (ULONG)(Target - GL_TEXTURE_CUBE_MAP_POSITIVE_X);
        if (Face == 0u)
            return &Tex->Level0;
        if (!Tex->CubeFaces)
        {
            if (!AllocCubeArray)
                return NULL;
            Tex->CubeFaces = (PPS4OGL_SURFACE_STORAGE)HeapAlloc(
                GetProcessHeap(), HEAP_ZERO_MEMORY, (PS4OGL_CUBE_FACES - 1u) * sizeof(PS4OGL_SURFACE_STORAGE));
            if (!Tex->CubeFaces)
                return NULL;
        }
        return &Tex->CubeFaces[Face - 1u];
    }
    return &Tex->Level0;
}

static BOOL
Ps4FboIsFlatMipTexture(GLenum Target)
{
    return Target == GL_TEXTURE_1D || Target == GL_TEXTURE_2D;
}

static BOOL
Ps4FboIsVolumeTexture(GLenum Target)
{
    return Target == GL_TEXTURE_3D || Target == GL_TEXTURE_2D_ARRAY;
}

static BOOL
Ps4FboIsLayeredMipTexture(GLenum Target)
{
    return Target == GL_TEXTURE_1D_ARRAY || Ps4FboIsVolumeTexture(Target);
}

static ULONG
Ps4FboMipLevelLimit(GLenum Target, GLint Level)
{
    if ((ULONG)Level >= PS4OGL_FBO_MIP_LEVELS)
        return 0u;
    return (Target == GL_TEXTURE_3D ? PS4OGL_FBO_MAX_VOLUME_DIM : PS4OGL_FBO_MAX_DIM) >> Level;
}

static BOOL
Ps4FboEnsureMips(PPS4OGL_TEXTURE_OBJ Tex)
{
    ULONG Faces = Tex->Target == GL_TEXTURE_CUBE_MAP ? PS4OGL_CUBE_FACES : 1u;
    if (!Tex->Mips)
        Tex->Mips = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                              Faces * (PS4OGL_FBO_MIP_LEVELS - 1u) * sizeof(*Tex->Mips));
    return Tex->Mips != NULL;
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboMipStorage(PPS4OGL_TEXTURE_OBJ Tex, GLint Level)
{
    if (!Tex || Ps4FboMipLevelLimit(Tex->Target, Level) == 0u)
        return NULL;
    if (Level == 0)
        return &Tex->Level0;
    return Tex->Mips ? &Tex->Mips[Level - 1] : NULL;
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboImageMipStorage(PPS4OGL_TEXTURE_OBJ Tex, GLenum Target, GLint Level, BOOL AllocateFace)
{
    if (!Ps4FboIsCubeFace(Target))
        return Ps4FboMipStorage(Tex, Level);
    if (!Tex || Tex->Target != GL_TEXTURE_CUBE_MAP || Ps4FboMipLevelLimit(Target, Level) == 0u)
        return NULL;
    if (Level == 0)
        return Ps4FboTexFaceStorage(Tex, Target, AllocateFace);
    return Tex->Mips ? &Tex->Mips[(Level - 1) * PS4OGL_CUBE_FACES + Target - GL_TEXTURE_CUBE_MAP_POSITIVE_X] : NULL;
}

static BOOL
Ps4FboGetCubeLevel(PPS4OGL_TEXTURE_OBJ Tex, GLint Level, PPS4OGL_SURFACE_STORAGE *Faces)
{
    ULONG Face;
    for (Face = 0u; Face < PS4OGL_CUBE_FACES; ++Face)
    {
        Faces[Face] = Ps4FboImageMipStorage(Tex, GL_TEXTURE_CUBE_MAP_POSITIVE_X + Face, Level, FALSE);
        if (!Faces[Face] || Faces[Face]->Width == 0u || Faces[Face]->Width != Faces[Face]->Height ||
            Faces[Face]->Width != Faces[0]->Width || Faces[Face]->InternalFormat != Faces[0]->InternalFormat)
            return FALSE;
    }
    return TRUE;
}

static VOID
Ps4FboFreeTextureStorage(PPS4OGL_FBO_STATE State, PPS4OGL_TEXTURE_OBJ Tex)
{
    ULONG i;

    Ps4OglGl3ReleaseTextureBuffer(Tex->BufferTexture.Buffer);
    Tex->BufferTexture.Buffer = NULL;
    Tex->BufferTexture.Format = NULL;
    Ps4FboFreeStorage(State, &Tex->Level0);
    if (Tex->MipSnapshot)
    {
        Ps4FboFreeStorage(State, &Tex->MipSnapshot->Storage);
        HeapFree(GetProcessHeap(), 0, Tex->MipSnapshot);
        Tex->MipSnapshot = NULL;
    }
    if (Tex->CubeFaces)
    {
        for (i = 0u; i < PS4OGL_CUBE_FACES - 1u; ++i)
            Ps4FboFreeStorage(State, &Tex->CubeFaces[i]);
        HeapFree(GetProcessHeap(), 0, Tex->CubeFaces);
        Tex->CubeFaces = NULL;
    }
    if (Tex->Mips)
    {
        ULONG Faces = Tex->Target == GL_TEXTURE_CUBE_MAP ? PS4OGL_CUBE_FACES : 1u;
        for (i = 0u; i < Faces * (PS4OGL_FBO_MIP_LEVELS - 1u); ++i)
            Ps4FboFreeStorage(State, &Tex->Mips[i]);
        HeapFree(GetProcessHeap(), 0, Tex->Mips);
        Tex->Mips = NULL;
    }
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboResolveAttachmentLayer(
    PPS4OGL_FBO_STATE State, const PS4OGL_FBO_ATTACH *Att, ULONG Layer, PULONG BaseRow)
{
    if (BaseRow != NULL)
        *BaseRow = 0u;
    if (!State || !Att || Att->ObjectSlot == 0u || (Att->Layer >= 0 && Layer != 0u))
        return NULL;

    if (Att->ObjectType == GL_TEXTURE)
    {
        PPS4OGL_TEXTURE_OBJ T = &State->Share->Textures[Att->ObjectSlot - 1u];
        if (Ps4FboIsLayeredMipTexture(T->Target))
        {
            PPS4OGL_SURFACE_STORAGE S = Ps4FboMipStorage(T, Att->Level);
            ULONG Slice = Att->Layer < 0 ? Layer : (ULONG)Att->Layer;
            if (!S || Att->Textarget != T->Target || Slice >= S->Depth)
                return NULL;
            if (BaseRow != NULL)
                *BaseRow = Slice * S->Height;
            return S;
        }
        if (Att->Layer < 0)
        {
            if (Att->Textarget == GL_TEXTURE_CUBE_MAP && Layer < PS4OGL_CUBE_FACES)
                return Ps4FboImageMipStorage(T, GL_TEXTURE_CUBE_MAP_POSITIVE_X + Layer, Att->Level, FALSE);
            return NULL;
        }
        if (Ps4FboIsFlatMipTexture(T->Target))
            return Att->Textarget == T->Target ? Ps4FboMipStorage(T, Att->Level) : NULL;
        if (State->CoreProfile && Ps4FboIsCubeFace(Att->Textarget))
            return Ps4FboImageMipStorage(T, Att->Textarget, Att->Level, FALSE);
        return Ps4FboTexFaceStorage(T, Att->Textarget, FALSE);
    }
    if (Att->ObjectType == GL_RENDERBUFFER)
        return &State->Share->Renderbuffers[Att->ObjectSlot - 1u].Storage;
    return NULL;
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboResolveAttachmentStorage(PPS4OGL_FBO_STATE State, const PS4OGL_FBO_ATTACH *Att)
{
    return Ps4FboResolveAttachmentLayer(State, Att, 0u, NULL);
}

static const PS4OGL_FBO_ATTACH *
Ps4FboGetFboDrawAttachment(PPS4OGL_FBO_STATE State, GLuint FboId, GLint DrawBufIndex)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    GLenum Buf;

    if (!State || FboId == 0u || DrawBufIndex < 0 || DrawBufIndex >= PS4OGL_FBO_MAX_COLOR_ATTACH)
        return NULL;
    Fbo = Ps4FboFindFbo(State, FboId, FALSE);
    if (!Fbo || DrawBufIndex >= Fbo->DrawBufferCount)
        return NULL;
    Buf = Fbo->DrawBuffers[DrawBufIndex];
    if (Buf < GL_COLOR_ATTACHMENT0 || Buf >= GL_COLOR_ATTACHMENT0 + PS4OGL_FBO_MAX_COLOR_ATTACH)
        return NULL;
    return &Fbo->Color[Buf - GL_COLOR_ATTACHMENT0];
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboGetFboDrawStorage(PPS4OGL_FBO_STATE State, GLuint FboId, GLint DrawBufIndex, PULONG BaseRow)
{
    return Ps4FboResolveAttachmentLayer(State, Ps4FboGetFboDrawAttachment(State, FboId, DrawBufIndex),
                                       0u, BaseRow);
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboGetFboReadStorage(PPS4OGL_FBO_STATE State, GLuint FboId, PULONG BaseRow)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    GLenum Buf;
    ULONG Idx;

    if (!State || FboId == 0u)
        return NULL;
    Fbo = Ps4FboFindFbo(State, FboId, FALSE);
    if (!Fbo)
        return NULL;
    Buf = Fbo->ReadBuffer;
    if (Buf < GL_COLOR_ATTACHMENT0 || Buf >= GL_COLOR_ATTACHMENT0 + PS4OGL_FBO_MAX_COLOR_ATTACH)
        return NULL;
    Idx = (ULONG)(Buf - GL_COLOR_ATTACHMENT0);
    return Ps4FboResolveAttachmentLayer(State, &Fbo->Color[Idx], 0u, BaseRow);
}

/* =========================================================================
 * Pixel Format Pack / Unpack Helpers (Native B8G8R8A8 = 0xAARRGGBB)
 * ========================================================================= */

static ULONG
Ps4FboBytesPerPixel(GLenum Format, GLenum Type)
{
    ULONG Comps = 4u;

    switch (Type)
    {
        case GL_UNSIGNED_BYTE_3_3_2:
        case GL_UNSIGNED_BYTE_2_3_3_REV:
            return 1u;
        case GL_UNSIGNED_INT_8_8_8_8:
        case GL_UNSIGNED_INT_8_8_8_8_REV:
        case GL_UNSIGNED_INT_10_10_10_2:
        case GL_UNSIGNED_INT_2_10_10_10_REV:
        case GL_UNSIGNED_INT_24_8:
        case GL_UNSIGNED_INT_5_9_9_9_REV:
        case GL_UNSIGNED_INT_10F_11F_11F_REV:
            return 4u;
        case GL_FLOAT_32_UNSIGNED_INT_24_8_REV:
            return 8u;
        case GL_UNSIGNED_SHORT_5_6_5:
        case GL_UNSIGNED_SHORT_5_6_5_REV:
        case GL_UNSIGNED_SHORT_5_5_5_1:
        case GL_UNSIGNED_SHORT_1_5_5_5_REV:
        case GL_UNSIGNED_SHORT_4_4_4_4:
        case GL_UNSIGNED_SHORT_4_4_4_4_REV:
            return 2u;
        default:
            break;
    }

    switch (Format)
    {
        case GL_RED:
        case GL_GREEN:
        case GL_BLUE:
        case GL_RED_INTEGER:
        case GL_ALPHA:
        case GL_LUMINANCE:
        case GL_DEPTH_COMPONENT:
        case GL_STENCIL_INDEX:
            Comps = 1u; break;
        case GL_RG:
        case GL_RG_INTEGER:
        case GL_LUMINANCE_ALPHA:
            Comps = 2u; break;
        case GL_RGB:
        case GL_BGR:
        case GL_RGB_INTEGER:
            Comps = 3u; break;
        default:
            Comps = 4u; break;
    }

    switch (Type)
    {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:
            return Comps;
        case GL_SHORT:
        case GL_UNSIGNED_SHORT:
        case GL_HALF_FLOAT:
            return Comps * 2u;
        case GL_INT:
        case GL_UNSIGNED_INT:
        case GL_FLOAT:
            return Comps * 4u;
        default:
            return Comps;
    }
}

static __inline ULONGLONG
Ps4FboLoadU64(const void *Ptr)
{
    ULONGLONG V;
    memcpy(&V, Ptr, sizeof(V));
    return V;
}

static __inline VOID
Ps4FboStoreU64(void *Ptr, ULONGLONG V)
{
    memcpy(Ptr, &V, sizeof(V));
}

static ULONG
Ps4FboUnpackScalarColor(const UCHAR *Src, ULONG Unit, BOOL Signed)
{
    ULONG Raw = 0u;
    ULONGLONG Value, Max = (1ULL << (Unit * 8u)) - 1u;

    memcpy(&Raw, Src, Unit);
    Value = Raw;
    if (Signed)
    {
        if (Value > Max / 2u)
            return 0u;
        /* OpenGL 3.2 section 3.7.2 uses (2c + 1)/(2^b - 1) for non-SNORM destinations. */
        Value = 2u * Value + 1u;
    }
    return (ULONG)((Value * 255u + Max / 2u) / Max);
}

static BOOL
Ps4FboUnpackScalarColorRow(const UCHAR *Src, ULONG *Dst, ULONG Count,
                         GLenum Format, GLenum Type, BOOL ForceOpaqueAlpha)
{
    ULONG Unit = Ps4FboBytesPerPixel(GL_RED, Type);
    ULONG Components, I;
    BOOL Signed = Type == GL_BYTE || Type == GL_SHORT || Type == GL_INT;

    switch (Format)
    {
        case GL_RED:
        case GL_RG:
        case GL_RGB:
        case GL_BGR:
        case GL_RGBA:
        case GL_BGRA:
        case GL_ALPHA:
        case GL_LUMINANCE:
        case GL_LUMINANCE_ALPHA:
            break;
        default:
            return FALSE;
    }
    Components = Ps4FboBytesPerPixel(Format, Type) / Unit;
    for (I = 0u; I < Count; ++I, Src += (SIZE_T)Components * Unit)
    {
        ULONG R = Ps4FboUnpackScalarColor(Src, Unit, Signed);
        ULONG G = Components >= 2u ? Ps4FboUnpackScalarColor(Src + Unit, Unit, Signed) : 0u;
        ULONG B = Components >= 3u ? Ps4FboUnpackScalarColor(Src + 2u * Unit, Unit, Signed) : 0u;
        ULONG A = Components == 4u && !ForceOpaqueAlpha
            ? Ps4FboUnpackScalarColor(Src + 3u * Unit, Unit, Signed) : 255u;

        if (Format == GL_BGR || Format == GL_BGRA)
        {
            ULONG First = R;
            R = B;
            B = First;
        }
        else if (Format == GL_LUMINANCE || Format == GL_LUMINANCE_ALPHA)
        {
            if (Format == GL_LUMINANCE_ALPHA && !ForceOpaqueAlpha)
                A = G;
            G = B = R;
        }
        else if (Format == GL_ALPHA)
        {
            A = ForceOpaqueAlpha ? 255u : R;
            R = 0u;
        }
        Dst[I] = (A << 24) | (R << 16) | (G << 8) | B;
    }
    return TRUE;
}

static VOID
Ps4FboUnpackRowToBgra(
    const UCHAR *Src,
    ULONG *Dst,
    ULONG Count,
    GLenum Format,
    GLenum Type,
    BOOL ForceOpaqueAlpha)
{
    ULONG i;
    ULONG AlphaMask = ForceOpaqueAlpha ? 0xFF000000u : 0x00000000u;

    /* Fast path 1: native BGRA 8888 (WineD3D primary path) */
    if ((Format == GL_BGRA || Format == GL_BGRA_INTEGER) &&
        (Type == GL_UNSIGNED_INT_8_8_8_8_REV || Type == GL_UNSIGNED_BYTE))
    {
        if (!ForceOpaqueAlpha)
        {
            memcpy(Dst, Src, (SIZE_T)Count * 4u);
        }
        else
        {
            const ULONGLONG Opaque64 = 0xFF000000FF000000ULL;
            i = 0u;
            /* Align Dst to 8 bytes for WC/GTT 64-bit stores */
            if (Count > 0u && (((UINT_PTR)Dst & 7u) != 0u))
            {
                ULONG P;
                memcpy(&P, Src, 4u);
                Dst[0] = P | 0xFF000000u;
                i = 1u;
            }
            for (; i + 8u <= Count; i += 8u)
            {
                ULONGLONG V0 = Ps4FboLoadU64(Src + (SIZE_T)(i + 0u) * 4u) | Opaque64;
                ULONGLONG V1 = Ps4FboLoadU64(Src + (SIZE_T)(i + 2u) * 4u) | Opaque64;
                ULONGLONG V2 = Ps4FboLoadU64(Src + (SIZE_T)(i + 4u) * 4u) | Opaque64;
                ULONGLONG V3 = Ps4FboLoadU64(Src + (SIZE_T)(i + 6u) * 4u) | Opaque64;
                Ps4FboStoreU64(&Dst[i + 0u], V0);
                Ps4FboStoreU64(&Dst[i + 2u], V1);
                Ps4FboStoreU64(&Dst[i + 4u], V2);
                Ps4FboStoreU64(&Dst[i + 6u], V3);
            }
            for (; i + 2u <= Count; i += 2u)
            {
                ULONGLONG V = Ps4FboLoadU64(Src + (SIZE_T)i * 4u) | Opaque64;
                Ps4FboStoreU64(&Dst[i], V);
            }
            if (i < Count)
            {
                ULONG P;
                memcpy(&P, Src + (SIZE_T)i * 4u, 4u);
                Dst[i] = P | 0xFF000000u;
            }
        }
        return;
    }

    /* Fast path 2: RGBA 8888 (64-bit SWAR 2 pixels per ULONGLONG) */
    if ((Format == GL_RGBA || Format == GL_RGBA_INTEGER) &&
        (Type == GL_UNSIGNED_BYTE || Type == GL_UNSIGNED_INT_8_8_8_8_REV))
    {
        const ULONGLONG AlphaMask64 = ForceOpaqueAlpha ? 0xFF000000FF000000ULL : 0ULL;
        i = 0u;
        if (Count > 0u && (((UINT_PTR)Dst & 7u) != 0u))
        {
            ULONG P;
            memcpy(&P, Src, 4u);
            Dst[0] = ((P & 0xFF00FF00u) | ((P & 0x00FF0000u) >> 16) | ((P & 0x000000FFu) << 16)) | AlphaMask;
            i = 1u;
        }
        for (; i + 2u <= Count; i += 2u)
        {
            ULONGLONG P = Ps4FboLoadU64(Src + (SIZE_T)i * 4u);
            ULONGLONG Bgra = (P & 0xFF00FF00FF00FF00ULL) |
                             ((P & 0x00FF000000FF0000ULL) >> 16) |
                             ((P & 0x000000FF000000FFULL) << 16) |
                             AlphaMask64;
            Ps4FboStoreU64(&Dst[i], Bgra);
        }
        if (i < Count)
        {
            ULONG P;
            memcpy(&P, Src + (SIZE_T)i * 4u, 4u);
            Dst[i] = ((P & 0xFF00FF00u) | ((P & 0x00FF0000u) >> 16) | ((P & 0x000000FFu) << 16)) | AlphaMask;
        }
        return;
    }

    /* Packed 16-bit formats */
    if (Type == GL_UNSIGNED_SHORT_5_6_5 || Type == GL_UNSIGNED_SHORT_5_6_5_REV)
    {
        const USHORT *S = (const USHORT *)Src;
        BOOL Rev = (Type == GL_UNSIGNED_SHORT_5_6_5_REV);
        BOOL IsBgr = (Format == GL_BGR);
        for (i = 0u; i < Count; i++)
        {
            USHORT V = S[i];
            ULONG C0 = ((V >> 11) & 0x1Fu); C0 = (C0 << 3) | (C0 >> 2);
            ULONG G  = ((V >> 5)  & 0x3Fu); G  = (G << 2)  | (G >> 4);
            ULONG C2 = (V & 0x1Fu);         C2 = (C2 << 3) | (C2 >> 2);
            ULONG R = (Rev ^ IsBgr) ? C2 : C0;
            ULONG B = (Rev ^ IsBgr) ? C0 : C2;
            Dst[i] = 0xFF000000u | (R << 16) | (G << 8) | B;
        }
        return;
    }
    if (Type == GL_UNSIGNED_SHORT_1_5_5_5_REV || Type == GL_UNSIGNED_SHORT_5_5_5_1)
    {
        const USHORT *S = (const USHORT *)Src;
        for (i = 0u; i < Count; i++)
        {
            USHORT V = S[i];
            ULONG C0, C1, C2, A;
            if (Type == GL_UNSIGNED_SHORT_1_5_5_5_REV)
            {
                A  = (V & 0x8000u) ? 255u : 0u;
                C2 = ((V >> 10) & 0x1Fu); C2 = (C2 << 3) | (C2 >> 2);
                C1 = ((V >> 5)  & 0x1Fu); C1 = (C1 << 3) | (C1 >> 2);
                C0 = (V & 0x1Fu);         C0 = (C0 << 3) | (C0 >> 2);
                if (Format == GL_BGRA)
                    Dst[i] = ((ForceOpaqueAlpha ? 255u : A) << 24) | (C2 << 16) | (C1 << 8) | C0;
                else
                    Dst[i] = ((ForceOpaqueAlpha ? 255u : A) << 24) | (C0 << 16) | (C1 << 8) | C2;
            }
            else
            {
                C0 = ((V >> 11) & 0x1Fu); C0 = (C0 << 3) | (C0 >> 2);
                C1 = ((V >> 6)  & 0x1Fu); C1 = (C1 << 3) | (C1 >> 2);
                C2 = ((V >> 1)  & 0x1Fu); C2 = (C2 << 3) | (C2 >> 2);
                A  = (V & 0x0001u) ? 255u : 0u;
                if (Format == GL_BGRA)
                    Dst[i] = ((ForceOpaqueAlpha ? 255u : A) << 24) | (C2 << 16) | (C1 << 8) | C0;
                else
                    Dst[i] = ((ForceOpaqueAlpha ? 255u : A) << 24) | (C0 << 16) | (C1 << 8) | C2;
            }
        }
        return;
    }
    if (Type == GL_UNSIGNED_SHORT_4_4_4_4_REV || Type == GL_UNSIGNED_SHORT_4_4_4_4)
    {
        const USHORT *S = (const USHORT *)Src;
        for (i = 0u; i < Count; i++)
        {
            USHORT V = S[i];
            ULONG C0, C1, C2, C3;
            if (Type == GL_UNSIGNED_SHORT_4_4_4_4_REV)
            {
                C3 = ((V >> 12) & 0xFu) * 17u;
                C2 = ((V >> 8)  & 0xFu) * 17u;
                C1 = ((V >> 4)  & 0xFu) * 17u;
                C0 = (V & 0xFu) * 17u;
            }
            else
            {
                C0 = ((V >> 12) & 0xFu) * 17u;
                C1 = ((V >> 8)  & 0xFu) * 17u;
                C2 = ((V >> 4)  & 0xFu) * 17u;
                C3 = (V & 0xFu) * 17u;
            }
            if (Format == GL_BGRA)
                Dst[i] = ((ForceOpaqueAlpha ? 255u : C3) << 24) | (C2 << 16) | (C1 << 8) | C0;
            else
                Dst[i] = ((ForceOpaqueAlpha ? 255u : C3) << 24) | (C0 << 16) | (C1 << 8) | C2;
        }
        return;
    }
    if (Type == GL_UNSIGNED_INT_2_10_10_10_REV)
    {
        const ULONG *S = (const ULONG *)Src;
        for (i = 0u; i < Count; i++)
        {
            ULONG V = S[i];
            ULONG C0 = (V & 0x3FFu) >> 2;
            ULONG C1 = ((V >> 10) & 0x3FFu) >> 2;
            ULONG C2 = ((V >> 20) & 0x3FFu) >> 2;
            ULONG A  = ((V >> 30) & 0x3u) * 85u;
            if (Format == GL_BGRA)
                Dst[i] = ((ForceOpaqueAlpha ? 255u : A) << 24) | (C2 << 16) | (C1 << 8) | C0;
            else
                Dst[i] = ((ForceOpaqueAlpha ? 255u : A) << 24) | (C0 << 16) | (C1 << 8) | C2;
        }
        return;
    }
    if (Type == GL_UNSIGNED_INT_8_8_8_8)
    {
        const ULONG *S = (const ULONG *)Src;
        for (i = 0u; i < Count; i++)
        {
            ULONG V = S[i];
            ULONG C0 = (V >> 24) & 0xFFu;
            ULONG C1 = (V >> 16) & 0xFFu;
            ULONG C2 = (V >> 8) & 0xFFu;
            ULONG C3 = V & 0xFFu;
            if (Format == GL_BGRA)
                Dst[i] = ((ForceOpaqueAlpha ? 255u : C3) << 24) | (C2 << 16) | (C1 << 8) | C0;
            else
                Dst[i] = ((ForceOpaqueAlpha ? 255u : C3) << 24) | (C0 << 16) | (C1 << 8) | C2;
        }
        return;
    }

    /* Component-wise byte/float/half-float unpack */
    if (Type == GL_UNSIGNED_BYTE)
    {
        if (Format == GL_RGB)
        {
            for (i = 0u; i < Count; i++)
            {
                const UCHAR *P = Src + (SIZE_T)i * 3u;
                Dst[i] = 0xFF000000u | ((ULONG)P[0] << 16) | ((ULONG)P[1] << 8) | P[2];
            }
            return;
        }
        if (Format == GL_BGR)
        {
            for (i = 0u; i < Count; i++)
            {
                const UCHAR *P = Src + (SIZE_T)i * 3u;
                Dst[i] = 0xFF000000u | ((ULONG)P[2] << 16) | ((ULONG)P[1] << 8) | P[0];
            }
            return;
        }
        if (Format == GL_RED || Format == GL_RED_INTEGER)
        {
            for (i = 0u; i < Count; i++)
                Dst[i] = 0xFF000000u | ((ULONG)Src[i] << 16);
            return;
        }
        if (Format == GL_RG || Format == GL_RG_INTEGER)
        {
            for (i = 0u; i < Count; i++)
                Dst[i] = 0xFF000000u | ((ULONG)Src[i * 2u] << 16) | ((ULONG)Src[i * 2u + 1u] << 8);
            return;
        }
        if (Format == GL_LUMINANCE)
        {
            for (i = 0u; i < Count; i++)
            {
                ULONG L = Src[i];
                Dst[i] = 0xFF000000u | (L << 16) | (L << 8) | L;
            }
            return;
        }
        if (Format == GL_LUMINANCE_ALPHA)
        {
            for (i = 0u; i < Count; i++)
            {
                ULONG L = Src[i * 2u];
                ULONG A = ForceOpaqueAlpha ? 255u : Src[i * 2u + 1u];
                Dst[i] = (A << 24) | (L << 16) | (L << 8) | L;
            }
            return;
        }
        if (Format == GL_ALPHA)
        {
            for (i = 0u; i < Count; i++)
                Dst[i] = ((ULONG)(ForceOpaqueAlpha ? 255u : Src[i]) << 24);
            return;
        }
    }

    if ((Type == GL_BYTE || Type == GL_SHORT || Type == GL_UNSIGNED_SHORT ||
         Type == GL_INT || Type == GL_UNSIGNED_INT) &&
        Ps4FboUnpackScalarColorRow(Src, Dst, Count, Format, Type, ForceOpaqueAlpha))
        return;

    if (Type == GL_FLOAT)
    {
        const float *F = (const float *)Src;
        ULONG Comps = Ps4FboBytesPerPixel(Format, Type) / sizeof(*F);
        for (i = 0u; i < Count; i++)
        {
            const float *P = F + (SIZE_T)i * Comps;
            UCHAR R = Ps4FboClampU8(P[0]);
            UCHAR G = (Comps >= 2u) ? Ps4FboClampU8(P[1]) : 0;
            UCHAR B = (Comps >= 3u) ? Ps4FboClampU8(P[2]) : 0;
            UCHAR A = (Comps >= 4u && !ForceOpaqueAlpha) ? Ps4FboClampU8(P[3]) : 255;
            if (Format == GL_BGRA || Format == GL_BGR) { UCHAR T = R; R = B; B = T; }
            if (Format == GL_LUMINANCE) { G = R; B = R; }
            if (Format == GL_LUMINANCE_ALPHA) { A = ForceOpaqueAlpha ? 255 : G; G = R; B = R; }
            if (Format == GL_ALPHA) { A = ForceOpaqueAlpha ? 255 : R; R = G = B = 0; }
            Dst[i] = ((ULONG)A << 24) | ((ULONG)R << 16) | ((ULONG)G << 8) | B;
        }
        return;
    }

    if (Type == GL_HALF_FLOAT)
    {
        const USHORT *H = (const USHORT *)Src;
        ULONG Comps = Ps4FboBytesPerPixel(Format, Type) / sizeof(*H);
        for (i = 0u; i < Count; i++)
        {
            const USHORT *P = H + (SIZE_T)i * Comps;
            UCHAR R = Ps4FboClampU8(Ps4FboHalfToFloat(P[0]));
            UCHAR G = (Comps >= 2u) ? Ps4FboClampU8(Ps4FboHalfToFloat(P[1])) : 0;
            UCHAR B = (Comps >= 3u) ? Ps4FboClampU8(Ps4FboHalfToFloat(P[2])) : 0;
            UCHAR A = (Comps >= 4u && !ForceOpaqueAlpha) ? Ps4FboClampU8(Ps4FboHalfToFloat(P[3])) : 255;
            if (Format == GL_BGRA || Format == GL_BGR) { UCHAR T = R; R = B; B = T; }
            Dst[i] = ((ULONG)A << 24) | ((ULONG)R << 16) | ((ULONG)G << 8) | B;
        }
        return;
    }

    if (Type == GL_UNSIGNED_INT_24_8)
    {
        memcpy(Dst, Src, (SIZE_T)Count * 4u);
        return;
    }

    /* Generic fallback: zero-fill opaque */
    for (i = 0u; i < Count; i++)
        Dst[i] = 0xFF000000u;
}

static VOID
Ps4FboPackRgb332Row(const ULONG *Src, UCHAR *Dst, ULONG Count, BOOL Reverse)
{
    ULONG I;

    for (I = 0u; I < Count; ++I)
    {
        ULONG P = Src[I];
        ULONG R = ((P >> 16) & 0xFFu) * 7u / 255u;
        ULONG G = ((P >> 8) & 0xFFu) * 7u / 255u;
        ULONG B = (P & 0xFFu) * 3u / 255u;
        Dst[I] = (UCHAR)(Reverse ? (B << 6) | (G << 3) | R : (R << 5) | (G << 2) | B);
    }
}

static ULONG
Ps4FboPackU8MiniFloat(ULONG Value, ULONG MantissaBits)
{
    ULONG Bits, Shift = 23u - MantissaBits;
    float F;

    if (Value == 0u)
        return 0u;

    /* A nonzero UNORM8 channel is always normal in these unsigned float formats. */
    F = (float)Value * (1.0f / 255.0f);
    memcpy(&Bits, &F, sizeof(Bits));
    return ((Bits + (1u << (Shift - 1u))) >> Shift) - ((127u - 15u) << MantissaBits);
}

static ULONG
Ps4FboPackU8Rgb9E5(ULONG R, ULONG G, ULONG B)
{
    ULONG MaxChannel = max(max(R, G), B);
    ULONG Exponent = 16u, Scale = 256u;

    if (MaxChannel == 0u)
        return 0u;

    /* Choose the smallest biased exponent whose rounded mantissas still fit. */
    while ((MaxChannel * (Scale * 2u) + 127u) / 255u < 512u)
    {
        --Exponent;
        Scale *= 2u;
    }
    return (Exponent << 27) | (((B * Scale + 127u) / 255u) << 18) |
           (((G * Scale + 127u) / 255u) << 9) | ((R * Scale + 127u) / 255u);
}

static VOID
Ps4FboPackRowFromBgra(
    const ULONG *Src,
    UCHAR *Dst,
    ULONG Count,
    GLenum Format,
    GLenum Type)
{
    ULONG i;

    /* Fast path 1: native BGRA 8888 (WineD3D check_fbo_compat, filling_convention, PBO test) */
    if ((Format == GL_BGRA || Format == GL_BGRA_INTEGER) &&
        (Type == GL_UNSIGNED_INT_8_8_8_8_REV || Type == GL_UNSIGNED_BYTE))
    {
        memcpy(Dst, Src, (SIZE_T)Count * 4u);
        return;
    }

    /* Fast path 2: RGBA 8888 */
    if ((Format == GL_RGBA || Format == GL_RGBA_INTEGER) &&
        (Type == GL_UNSIGNED_BYTE || Type == GL_UNSIGNED_INT_8_8_8_8_REV))
    {
        ULONG *D = (ULONG *)Dst;
        for (i = 0u; i < Count; i++)
        {
            ULONG P = Src[i];
            D[i] = (P & 0xFF00FF00u) | ((P & 0x00FF0000u) >> 16) | ((P & 0x000000FFu) << 16);
        }
        return;
    }

    if (Type == GL_UNSIGNED_INT_8_8_8_8)
    {
        ULONG *D = (ULONG *)Dst;
        for (i = 0u; i < Count; i++)
        {
            ULONG P = Src[i];
            ULONG A = (P >> 24) & 0xFFu;
            ULONG R = (P >> 16) & 0xFFu;
            ULONG G = (P >> 8) & 0xFFu;
            ULONG B = P & 0xFFu;
            if (Format == GL_BGRA)
                D[i] = (B << 24) | (G << 16) | (R << 8) | A;
            else
                D[i] = (R << 24) | (G << 16) | (B << 8) | A;
        }
        return;
    }

    if (Type == GL_UNSIGNED_BYTE_3_3_2 || Type == GL_UNSIGNED_BYTE_2_3_3_REV)
    {
        Ps4FboPackRgb332Row(Src, Dst, Count, Type == GL_UNSIGNED_BYTE_2_3_3_REV);
        return;
    }

    if (Type == GL_UNSIGNED_INT_10_10_10_2 || Type == GL_UNSIGNED_INT_2_10_10_10_REV ||
        Type == GL_UNSIGNED_INT_10F_11F_11F_REV || Type == GL_UNSIGNED_INT_5_9_9_9_REV)
    {
        for (i = 0u; i < Count; ++i)
        {
            ULONG P = Src[i];
            ULONG R = (P >> 16) & 0xFFu, G = (P >> 8) & 0xFFu, B = P & 0xFFu;
            ULONG Packed;

            if (Type == GL_UNSIGNED_INT_10F_11F_11F_REV)
            {
                Packed = (Ps4FboPackU8MiniFloat(B, 5u) << 22) |
                         (Ps4FboPackU8MiniFloat(G, 6u) << 11) | Ps4FboPackU8MiniFloat(R, 6u);
            }
            else if (Type == GL_UNSIGNED_INT_5_9_9_9_REV)
            {
                Packed = Ps4FboPackU8Rgb9E5(R, G, B);
            }
            else
            {
                ULONG A = (P >> 24) * 3u / 255u;
                ULONG C0 = (Format == GL_BGRA ? B : R) * 1023u / 255u;
                ULONG C1 = G * 1023u / 255u;
                ULONG C2 = (Format == GL_BGRA ? R : B) * 1023u / 255u;
                Packed = (Type == GL_UNSIGNED_INT_2_10_10_10_REV)
                       ? (A << 30) | (C2 << 20) | (C1 << 10) | C0
                       : (C0 << 22) | (C1 << 12) | (C2 << 2) | A;
            }
            memcpy(Dst + (SIZE_T)i * sizeof(Packed), &Packed, sizeof(Packed));
        }
        return;
    }

    if (Type == GL_UNSIGNED_SHORT_5_6_5 || Type == GL_UNSIGNED_SHORT_5_6_5_REV)
    {
        USHORT *D = (USHORT *)Dst;
        BOOL SwapRb = ((Type == GL_UNSIGNED_SHORT_5_6_5_REV) ^ (Format == GL_BGR));
        for (i = 0u; i < Count; i++)
        {
            ULONG P = Src[i];
            ULONG R = (P >> 19) & 0x1Fu;
            ULONG G = (P >> 10) & 0x3Fu;
            ULONG B = (P >> 3) & 0x1Fu;
            D[i] = SwapRb ? (USHORT)((B << 11) | (G << 5) | R)
                          : (USHORT)((R << 11) | (G << 5) | B);
        }
        return;
    }

    if (Type == GL_UNSIGNED_SHORT_1_5_5_5_REV || Type == GL_UNSIGNED_SHORT_5_5_5_1)
    {
        USHORT *D = (USHORT *)Dst;
        for (i = 0u; i < Count; i++)
        {
            ULONG P = Src[i];
            ULONG A = (P >> 31) & 1u;
            ULONG R = (P >> 19) & 0x1Fu;
            ULONG G = (P >> 11) & 0x1Fu;
            ULONG B = (P >> 3) & 0x1Fu;
            if (Type == GL_UNSIGNED_SHORT_1_5_5_5_REV)
            {
                D[i] = (Format == GL_BGRA)
                     ? (USHORT)((A << 15) | (R << 10) | (G << 5) | B)
                     : (USHORT)((A << 15) | (B << 10) | (G << 5) | R);
            }
            else
            {
                D[i] = (Format == GL_BGRA)
                     ? (USHORT)((B << 11) | (G << 6) | (R << 1) | A)
                     : (USHORT)((R << 11) | (G << 6) | (B << 1) | A);
            }
        }
        return;
    }

    if (Type == GL_UNSIGNED_SHORT_4_4_4_4_REV || Type == GL_UNSIGNED_SHORT_4_4_4_4)
    {
        USHORT *D = (USHORT *)Dst;
        for (i = 0u; i < Count; i++)
        {
            ULONG P = Src[i];
            ULONG A = (P >> 28) & 0xFu;
            ULONG R = (P >> 20) & 0xFu;
            ULONG G = (P >> 12) & 0xFu;
            ULONG B = (P >> 4) & 0xFu;
            if (Type == GL_UNSIGNED_SHORT_4_4_4_4_REV)
            {
                D[i] = (Format == GL_BGRA)
                     ? (USHORT)((A << 12) | (R << 8) | (G << 4) | B)
                     : (USHORT)((A << 12) | (B << 8) | (G << 4) | R);
            }
            else
            {
                D[i] = (Format == GL_BGRA)
                     ? (USHORT)((B << 12) | (G << 8) | (R << 4) | A)
                     : (USHORT)((R << 12) | (G << 8) | (B << 4) | A);
            }
        }
        return;
    }

    if (Type == GL_UNSIGNED_BYTE)
    {
        if (Format == GL_RGB)
        {
            for (i = 0u; i < Count; i++)
            {
                ULONG P = Src[i];
                Dst[i * 3u + 0u] = (UCHAR)((P >> 16) & 0xFFu);
                Dst[i * 3u + 1u] = (UCHAR)((P >> 8) & 0xFFu);
                Dst[i * 3u + 2u] = (UCHAR)(P & 0xFFu);
            }
            return;
        }
        if (Format == GL_BGR)
        {
            for (i = 0u; i < Count; i++)
            {
                ULONG P = Src[i];
                Dst[i * 3u + 0u] = (UCHAR)(P & 0xFFu);
                Dst[i * 3u + 1u] = (UCHAR)((P >> 8) & 0xFFu);
                Dst[i * 3u + 2u] = (UCHAR)((P >> 16) & 0xFFu);
            }
            return;
        }
        if (Format == GL_RED || Format == GL_GREEN || Format == GL_BLUE ||
            Format == GL_RED_INTEGER || Format == GL_LUMINANCE)
        {
            ULONG Shift = (Format == GL_GREEN) ? 8u : (Format == GL_BLUE) ? 0u : 16u;
            for (i = 0u; i < Count; i++)
                Dst[i] = (UCHAR)(Src[i] >> Shift);
            return;
        }
        if (Format == GL_RG || Format == GL_RG_INTEGER)
        {
            for (i = 0u; i < Count; i++)
            {
                Dst[i * 2u + 0u] = (UCHAR)((Src[i] >> 16) & 0xFFu);
                Dst[i * 2u + 1u] = (UCHAR)((Src[i] >> 8) & 0xFFu);
            }
            return;
        }
        if (Format == GL_LUMINANCE_ALPHA)
        {
            for (i = 0u; i < Count; i++)
            {
                Dst[i * 2u + 0u] = (UCHAR)((Src[i] >> 16) & 0xFFu);
                Dst[i * 2u + 1u] = (UCHAR)((Src[i] >> 24) & 0xFFu);
            }
            return;
        }
        if (Format == GL_ALPHA)
        {
            for (i = 0u; i < Count; i++)
                Dst[i] = (UCHAR)((Src[i] >> 24) & 0xFFu);
            return;
        }
        if (Format == GL_STENCIL_INDEX)
        {
            for (i = 0u; i < Count; i++)
                Dst[i] = (UCHAR)(Src[i] & 0xFFu);
            return;
        }
    }

    if (Type == GL_BYTE || Type == GL_SHORT || Type == GL_UNSIGNED_SHORT ||
        Type == GL_INT || Type == GL_UNSIGNED_INT || Type == GL_FLOAT || Type == GL_HALF_FLOAT)
    {
        ULONG Shift[4] = {16u, 8u, 0u, 24u};
        ULONG Unit = Ps4FboBytesPerPixel(GL_RED, Type);
        ULONG Comps = Ps4FboBytesPerPixel(Format, Type) / Unit;
        const float Inv255 = 1.0f / 255.0f;

        switch (Format)
        {
            case GL_BGR:
            case GL_BGRA: Shift[0] = 0u; Shift[2] = 16u; break;
            case GL_GREEN: Shift[0] = 8u; break;
            case GL_BLUE: Shift[0] = 0u; break;
            case GL_ALPHA: Shift[0] = 24u; break;
            case GL_LUMINANCE_ALPHA: Shift[1] = 24u; break;
            default: break;
        }

        for (i = 0u; i < Count; i++)
        {
            ULONG P = Src[i];
            ULONG C;
            for (C = 0u; C < Comps; ++C, Dst += Unit)
            {
                ULONG V = (P >> Shift[C]) & 0xFFu;
                ULONG Datum = V;

                /* Table 4.9: scale V/255 to the full range before the signed bias and truncation. */
                switch (Type)
                {
                    case GL_BYTE:           Datum = ((LONG)V - 1) / 2; break;
                    case GL_SHORT:          Datum = ((LONG)(V * 0x0101u) - 1) / 2; break;
                    case GL_INT:            Datum = ((LONGLONG)(V * 0x01010101u) - 1) / 2; break;
                    case GL_UNSIGNED_SHORT: Datum = V * 0x0101u; break;
                    case GL_UNSIGNED_INT:   Datum = V * 0x01010101u; break;
                    case GL_HALF_FLOAT:     Datum = Ps4FboFloatToHalf((float)V * Inv255); break;
                    case GL_FLOAT:
                    {
                        float F = (float)V * Inv255;
                        memcpy(&Datum, &F, sizeof(F));
                        break;
                    }
                }
                memcpy(Dst, &Datum, Unit);
            }
        }
        return;
    }

    if (Type == GL_UNSIGNED_INT_24_8)
    {
        memcpy(Dst, Src, (SIZE_T)Count * 4u);
        return;
    }

    ZeroMemory(Dst, (SIZE_T)Count * Ps4FboBytesPerPixel(Format, Type));
}

/* =========================================================================
 * Lifecycle
 * ========================================================================= */

PPS4OGL_FBO_SHARE_GROUP
Ps4OglFboCreateShareGroup(
    _In_ const PS4OGL_FBO_HOST *Host)
{
    PPS4OGL_FBO_SHARE_GROUP Share;

    Share = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Share));
    if (!Share)
        return NULL;

    /* Commit slots on demand without moving records referenced by another context. */
    Share->Textures = VirtualAlloc(NULL, PS4OGL_FBO_MAX_TEXTURES * sizeof(*Share->Textures),
                                   MEM_RESERVE, PAGE_READWRITE);
    Share->Renderbuffers = VirtualAlloc(NULL, PS4OGL_FBO_MAX_RENDERBUFFERS * sizeof(*Share->Renderbuffers),
                                        MEM_RESERVE, PAGE_READWRITE);
    if (!Share->Textures || !Share->Renderbuffers ||
        !InitializeCriticalSectionAndSpinCount(&Share->ObjectsLock, 0u))
    {
        if (Share->Textures)
            VirtualFree(Share->Textures, 0u, MEM_RELEASE);
        if (Share->Renderbuffers)
            VirtualFree(Share->Renderbuffers, 0u, MEM_RELEASE);
        HeapFree(GetProcessHeap(), 0, Share);
        return NULL;
    }

    Share->Host = *Host;
    Share->NextTexId = 1u;
    Share->NextRboId = 1u;
    return Share;
}

PPS4OGL_FBO_STATE
Ps4OglFboCreateState(
    _In_ PPS4OGL_FBO_SHARE_GROUP Share,
    _In_ BOOL CoreProfile,
    _In_ BOOL DoubleBuffered)
{
    PPS4OGL_FBO_STATE State = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*State));
    if (!State)
        return NULL;
    State->Share = Share;
    State->Host = Share->Host;
    State->CoreProfile = CoreProfile;
    State->DoubleBuffered = DoubleBuffered;
    State->NextFboId = 1u;
    State->DefaultDrawBuffers[0] = DoubleBuffered ? GL_BACK : GL_FRONT;
    State->DefaultReadBuffer = State->DefaultDrawBuffers[0];
    State->UnpackAlignment = 4;
    State->PackAlignment = 4;
    return State;
}

static VOID
Ps4FboReleaseTextureLocked(PPS4OGL_FBO_STATE State, PPS4OGL_TEXTURE_OBJ T)
{
    if (--T->RetainCount == 0u && T->NameDeleted)
    {
        Ps4FboFreeTextureStorage(State, T);
        T->Used = FALSE;
    }
}

static VOID
Ps4FboReleaseRenderbufferLocked(PPS4OGL_FBO_STATE State, PPS4OGL_RENDERBUFFER_OBJ R)
{
    if (--R->RetainCount == 0u && R->NameDeleted)
    {
        Ps4FboFreeStorage(State, &R->Storage);
        R->Used = FALSE;
    }
}

static VOID
Ps4FboReleaseAttachment(PPS4OGL_FBO_STATE State, PS4OGL_FBO_ATTACH *Att)
{
    if (Att->ObjectSlot == 0u)
        return;
    EnterCriticalSection(&State->Share->ObjectsLock);
    if (Att->ObjectType == GL_TEXTURE)
    {
        Ps4FboReleaseTextureLocked(State, &State->Share->Textures[Att->ObjectSlot - 1u]);
    }
    else
    {
        PPS4OGL_RENDERBUFFER_OBJ R = &State->Share->Renderbuffers[Att->ObjectSlot - 1u];
        Ps4FboReleaseRenderbufferLocked(State, R);
    }
    LeaveCriticalSection(&State->Share->ObjectsLock);
    ZeroMemory(Att, sizeof(*Att));
}

static VOID
Ps4FboReleaseFramebufferAttachments(PPS4OGL_FBO_STATE State, PPS4OGL_FRAMEBUFFER_OBJ Fbo)
{
    ULONG i;
    for (i = 0u; i < PS4OGL_FBO_MAX_COLOR_ATTACH; ++i)
        Ps4FboReleaseAttachment(State, &Fbo->Color[i]);
    Ps4FboReleaseAttachment(State, &Fbo->Depth);
    Ps4FboReleaseAttachment(State, &Fbo->Stencil);
}

static VOID
Ps4FboDetachBoundObject(PPS4OGL_FBO_STATE State, GLenum Type, ULONG Slot)
{
    GLuint Bindings[2] = {State->DrawFbo, State->ReadFbo};
    ULONG i, j;

    for (i = 0u; i < ARRAYSIZE(Bindings); ++i)
    {
        PPS4OGL_FRAMEBUFFER_OBJ Fbo;
        if (i != 0u && Bindings[i] == Bindings[0])
            break;
        Fbo = Ps4FboFindFbo(State, Bindings[i], FALSE);
        if (!Fbo)
            continue;
        for (j = 0u; j < PS4OGL_FBO_MAX_COLOR_ATTACH; ++j)
        {
            if (Fbo->Color[j].ObjectType == Type && Fbo->Color[j].ObjectSlot == Slot)
                Ps4FboReleaseAttachment(State, &Fbo->Color[j]);
        }
        if (Fbo->Depth.ObjectType == Type && Fbo->Depth.ObjectSlot == Slot)
            Ps4FboReleaseAttachment(State, &Fbo->Depth);
        if (Fbo->Stencil.ObjectType == Type && Fbo->Stencil.ObjectSlot == Slot)
            Ps4FboReleaseAttachment(State, &Fbo->Stencil);
    }
}

BOOL
Ps4OglFboHasObjectReferences(_In_ PPS4OGL_FBO_STATE State)
{
    ULONG i, j;
    if (State->BoundRbo || State->DefaultBufferTexture.Buffer)
        return TRUE;
    for (i = 0u; i < PS4OGL_MAX_COMBINED_TEX_UNITS; ++i)
        for (j = 0u; j < Ps4FboTextureBindingCount; ++j)
            if (State->TextureUnits[i][j])
                return TRUE;
    for (i = 0u; i < State->FramebufferCap; ++i)
    {
        const PS4OGL_FRAMEBUFFER_OBJ *Fbo = &State->Framebuffers[i];
        if (!Fbo->Used)
            continue;
        if (Fbo->Depth.ObjectSlot != 0u || Fbo->Stencil.ObjectSlot != 0u)
            return TRUE;
        for (j = 0u; j < PS4OGL_FBO_MAX_COLOR_ATTACH; ++j)
            if (Fbo->Color[j].ObjectSlot != 0u)
                return TRUE;
    }
    return FALSE;
}

VOID
Ps4OglFboChangeShareGroup(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ PPS4OGL_FBO_SHARE_GROUP Share)
{
    Ps4FboDestroyStagingRing(State);
    State->StagingRingNext = 0u;
    State->StagingMapFailed = FALSE;
    State->Share = Share;
    State->Host = Share->Host;
}

VOID
Ps4OglFboDestroyShareGroup(
    _In_opt_ PPS4OGL_FBO_SHARE_GROUP Share)
{
    PS4OGL_FBO_STATE State = {0};
    ULONG i;

    if (!Share)
        return;
    State.Host = Share->Host;
    Ps4FboFreeStorage(&State, &Share->IncompleteMip);

    if (Share->Textures)
    {
        for (i = 0u; i < Share->TextureCap; i++)
        {
            if (Share->Textures[i].Used)
                Ps4FboFreeTextureStorage(&State, &Share->Textures[i]);
        }
        VirtualFree(Share->Textures, 0u, MEM_RELEASE);
    }

    if (Share->Renderbuffers)
    {
        for (i = 0u; i < Share->RenderbufferCap; i++)
        {
            if (Share->Renderbuffers[i].Used)
                Ps4FboFreeStorage(&State, &Share->Renderbuffers[i].Storage);
        }
        VirtualFree(Share->Renderbuffers, 0u, MEM_RELEASE);
    }
    DeleteCriticalSection(&Share->ObjectsLock);
    HeapFree(GetProcessHeap(), 0, Share);
}

VOID
Ps4OglFboDestroyState(
    _In_opt_ PPS4OGL_FBO_STATE State)
{
    ULONG i, j;
    if (!State)
        return;
    Ps4OglGl3ReleaseTextureBuffer(State->DefaultBufferTexture.Buffer);
    EnterCriticalSection(&State->Share->ObjectsLock);
    if (State->BoundRbo)
        Ps4FboReleaseRenderbufferLocked(State, State->BoundRbo);
    for (i = 0u; i < PS4OGL_MAX_COMBINED_TEX_UNITS; ++i)
        for (j = 0u; j < Ps4FboTextureBindingCount; ++j)
            if (State->TextureUnits[i][j])
                Ps4FboReleaseTextureLocked(State, State->TextureUnits[i][j]);
    LeaveCriticalSection(&State->Share->ObjectsLock);
    if (State->Framebuffers)
    {
        for (i = 0u; i < State->FramebufferCap; ++i)
            if (State->Framebuffers[i].Used)
                Ps4FboReleaseFramebufferAttachments(State, &State->Framebuffers[i]);
        HeapFree(GetProcessHeap(), 0, State->Framebuffers);
    }
    Ps4FboDestroyStagingRing(State);
    HeapFree(GetProcessHeap(), 0, State);
}

/* =========================================================================
 * Active FBO & Texture Queries
 * ========================================================================= */

BOOL
Ps4OglFboDrawsFrontColor(const PS4OGL_FBO_STATE *State)
{
    return State && State->CoreProfile && State->DoubleBuffered && State->DrawFbo == 0u &&
        (State->DefaultDrawBuffers[0] == GL_FRONT || State->DefaultDrawBuffers[0] == GL_FRONT_LEFT);
}

BOOL
Ps4OglFboDrawsFrontAndBack(const PS4OGL_FBO_STATE *State)
{
    return State && State->CoreProfile && State->DoubleBuffered && State->DrawFbo == 0u &&
        (State->DefaultDrawBuffers[0] == GL_FRONT_AND_BACK || State->DefaultDrawBuffers[0] == GL_LEFT);
}

BOOL
Ps4OglFboDefaultColorWritesDisabled(const PS4OGL_FBO_STATE *State)
{
    return State && State->CoreProfile && State->DrawFbo == 0u && State->DefaultDrawBuffers[0] == GL_NONE;
}

BOOL
Ps4OglFboHasExtraDefaultDrawBuffers(const PS4OGL_FBO_STATE *State)
{
    if (State && State->CoreProfile && State->DrawFbo == 0u)
        for (GLuint Slot = 1u; Slot < PS4OGL_FBO_MAX_COLOR_ATTACH; ++Slot)
            if (State->DefaultDrawBuffers[Slot] != GL_NONE)
                return TRUE;
    return FALSE;
}

VOID
Ps4OglFboDefaultColorTargets(const PS4OGL_FBO_STATE *State, GLuint Slot, BOOL *Main, BOOL *Front)
{
    GLenum Buffer;
    *Main = *Front = FALSE;
    if (!State || State->DrawFbo != 0u || Slot >= PS4OGL_FBO_MAX_COLOR_ATTACH)
        return;
    Buffer = State->DefaultDrawBuffers[Slot];
    if (Buffer == GL_NONE)
        return;
    if (!State->CoreProfile || !State->DoubleBuffered)
        *Main = TRUE;
    else
    {
        *Main = Buffer == GL_BACK || Buffer == GL_BACK_LEFT ||
                Buffer == GL_LEFT || Buffer == GL_FRONT_AND_BACK;
        *Front = Buffer == GL_FRONT || Buffer == GL_FRONT_LEFT ||
                 Buffer == GL_LEFT || Buffer == GL_FRONT_AND_BACK;
    }
}

GLuint
Ps4OglFboGetDrawBinding(
    _In_ PPS4OGL_FBO_STATE State)
{
    return State ? State->DrawFbo : 0u;
}

GLuint
Ps4OglFboGetReadBinding(
    _In_ PPS4OGL_FBO_STATE State)
{
    return State ? State->ReadFbo : 0u;
}

static BOOL
Ps4FboDescribeStorage(
    const PS4OGL_SURFACE_STORAGE *S,
    PPS4OGL_HW_SURFACE_DESC OutDesc)
{
    if (!S || !OutDesc || S->Width == 0u || S->Height == 0u)
        return FALSE;

    ZeroMemory(OutDesc, sizeof(*OutDesc));
    OutDesc->BoHandle = S->BoHandle;
    OutDesc->Width = S->Width;
    OutDesc->Height = S->Height;
    OutDesc->Depth = S->Depth;
    OutDesc->PitchPixels = S->PitchPixels;
    OutDesc->IsDefaultFb = FALSE;
    OutDesc->IsDepthStencil = S->IsDepthStencil;
    OutDesc->InternalFormat = S->InternalFormat;
    OutDesc->LastFence = S->LastFence;
    OutDesc->LastFenceRing = S->LastFenceRing;
    return TRUE;
}

static BOOL
Ps4FboFillDescFromStorage(
    const PS4OGL_SURFACE_STORAGE *S,
    PPS4OGL_HW_SURFACE_DESC OutDesc)
{
    return S && S->BoHandle != 0u && Ps4FboDescribeStorage(S, OutDesc);
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboGetFboDepthStorage(PPS4OGL_FBO_STATE State, GLuint FboId)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    PPS4OGL_SURFACE_STORAGE S = NULL;

    if (!State || FboId == 0u)
        return NULL;
    Fbo = Ps4FboFindFbo(State, FboId, FALSE);
    if (!Fbo)
        return NULL;
    if (Fbo->Depth.ObjectName != 0u)
        S = Ps4FboResolveAttachmentStorage(State, &Fbo->Depth);
    if (!S && Fbo->Stencil.ObjectName != 0u)
        S = Ps4FboResolveAttachmentStorage(State, &Fbo->Stencil);
    return S;
}

ULONG
Ps4OglFboDepthFormatToPs43d(
    _In_ GLenum InternalFormat)
{
    switch (InternalFormat)
    {
        case GL_DEPTH_STENCIL:
        case GL_DEPTH24_STENCIL8:
        case GL_DEPTH32F_STENCIL8:
        case GL_STENCIL_INDEX:
        case GL_STENCIL_INDEX1:
        case GL_STENCIL_INDEX4:
        case GL_STENCIL_INDEX8:
        case GL_STENCIL_INDEX16:
            return (ULONG)PS4_3D_FMT_D24_UNORM_S8_UINT;
        default:
            return (ULONG)PS4_3D_FMT_D32_FLOAT;
    }
}

ULONGLONG
Ps4OglStencilPlaneOffset(ULONG PitchPixels, ULONG Height)
{
    /* Liverpool places S8 after the padded, 256-byte-aligned Z32 plane. */
    return ((ULONGLONG)PitchPixels * ((Height + 7ULL) & ~7ULL) *
            sizeof(GLfloat) + 255ULL) & ~255ULL;
}

ULONG
Ps4OglFboDepthMicrotileIndex(ULONG X, ULONG Y)
{
    ULONG Index = 0u, Bit;

    /* A single-sample depth microtile interleaves x and y bits in an 8x8 block. */
    for (Bit = 0u; Bit < 3u; ++Bit)
    {
        Index |= ((X >> Bit) & 1u) << (2u * Bit);
        Index |= ((Y >> Bit) & 1u) << (2u * Bit + 1u);
    }
    return Index;
}

BOOL
Ps4OglFboGetDrawSurfaceAt(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLuint Slot,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc)
{
    PPS4OGL_SURFACE_STORAGE S;
    ULONG BaseRow;

    if (!State || !OutDesc)
        return FALSE;

    if (State->DrawFbo == 0u)
    {
        if (Slot != 0u || !State->Host.GetDefaultDrawFb)
            return FALSE;
        return State->Host.GetDefaultDrawFb(State->Host.Context, OutDesc);
    }

    S = Ps4FboGetFboDrawStorage(State, State->DrawFbo, Slot, &BaseRow);
    if (!Ps4FboDescribeStorage(S, OutDesc))
        return FALSE;
    OutDesc->BaseRow = BaseRow;
    return TRUE;
}

BOOL
Ps4OglFboGetDrawSurface(
    _In_ PPS4OGL_FBO_STATE State,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc)
{
    PS4OGL_HW_SURFACE_DESC Surface;

    if (!OutDesc || !Ps4OglFboGetDrawSurfaceAt(State, 0u, &Surface) || Surface.BoHandle == 0u)
        return FALSE;
    *OutDesc = Surface;
    return TRUE;
}

BOOL
Ps4OglFboGetDrawDepthSurface(
    _In_ PPS4OGL_FBO_STATE State,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    PPS4OGL_SURFACE_STORAGE S;

    if (!State || !OutDesc || State->DrawFbo == 0u)
        return FALSE;

    S = Ps4FboGetFboDepthStorage(State, State->DrawFbo);
    if (!Ps4FboFillDescFromStorage(S, OutDesc))
        return FALSE;

    /* If both depth and stencil are attached to the same FBO storage, ensure D24S8 format */
    Fbo = Ps4FboFindFbo(State, State->DrawFbo, FALSE);
    if (Fbo && Fbo->Stencil.ObjectName != 0u &&
        Ps4OglFboDepthFormatToPs43d(OutDesc->InternalFormat) == (ULONG)PS4_3D_FMT_D32_FLOAT)
    {
        OutDesc->InternalFormat = GL_DEPTH24_STENCIL8;
    }
    return TRUE;
}

BOOL
Ps4OglFboGetReadSurface(
    _In_ PPS4OGL_FBO_STATE State,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc)
{
    PPS4OGL_SURFACE_STORAGE S;
    ULONG BaseRow;

    if (!State || !OutDesc)
        return FALSE;

    if (State->ReadFbo == 0u)
    {
        if (!State->Host.GetDefaultFb)
            return FALSE;
        return State->Host.GetDefaultFb(State->Host.Context, OutDesc);
    }

    S = Ps4FboGetFboReadStorage(State, State->ReadFbo, &BaseRow);
    if (S && S->PendingClear)
        Ps4FboFlushPendingClear(State, S);
    if (!Ps4FboFillDescFromStorage(S, OutDesc))
        return FALSE;
    OutDesc->BaseRow = BaseRow;
    return TRUE;
}

VOID
Ps4OglFboMarkDrawSurfaceDirtyAt(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLuint Slot,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring)
{
    PPS4OGL_SURFACE_STORAGE S;

    if (!State)
        return;

    if (State->DrawFbo == 0u)
    {
        if (Slot == 0u && State->Host.MarkDefaultFbHwDirty)
            State->Host.MarkDefaultFbHwDirty(State->Host.Context, Ps4OglFboDrawsFrontColor(State), Fence, Ring);
        return;
    }

    S = Ps4FboGetFboDrawStorage(State, State->DrawFbo, Slot, NULL);
    if (S)
    {
        S->LastFence = Fence;
        S->LastFenceRing = Ring;
        S->InMipSnapshot = FALSE;
    }
}

VOID
Ps4OglFboMarkDrawSurfaceDirty(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring)
{
    Ps4OglFboMarkDrawSurfaceDirtyAt(State, 0u, Fence, Ring);
}

VOID
Ps4OglFboMarkDrawDepthDirty(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring)
{
    PPS4OGL_SURFACE_STORAGE S;

    if (!State || State->DrawFbo == 0u)
        return;

    S = Ps4FboGetFboDepthStorage(State, State->DrawFbo);
    if (S)
    {
        S->LastFence = Fence;
        S->LastFenceRing = Ring;
    }
}

static BOOL
Ps4FboReadsFrontColor(const PS4OGL_FBO_STATE *State)
{
    return State->CoreProfile && State->DoubleBuffered && State->ReadFbo == 0u &&
        (State->DefaultReadBuffer == GL_FRONT || State->DefaultReadBuffer == GL_FRONT_LEFT ||
         State->DefaultReadBuffer == GL_LEFT || State->DefaultReadBuffer == GL_FRONT_AND_BACK);
}

VOID
Ps4OglFboMarkReadSurfaceUsed(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring)
{
    PPS4OGL_SURFACE_STORAGE S;

    if (!State || Fence == 0ULL)
        return;

    if (State->ReadFbo == 0u)
    {
        if (State->Host.MarkDefaultFbReadUsed)
            State->Host.MarkDefaultFbReadUsed(State->Host.Context, Ps4FboReadsFrontColor(State), Fence, Ring);
        return;
    }

    S = Ps4FboGetFboReadStorage(State, State->ReadFbo, NULL);
    if (S)
    {
        S->LastFence = Fence;
        S->LastFenceRing = Ring;
    }
}

static PPS4OGL_TEXTURE_OBJ
Ps4FboFindUnitTexture(PPS4OGL_FBO_STATE State, ULONG TextureUnit, GLenum Target)
{
    PPS4OGL_TEXTURE_OBJ Tex;

    if (TextureUnit >= PS4OGL_MAX_COMBINED_TEX_UNITS)
        TextureUnit = 0u;
    Tex = State->TextureUnits[TextureUnit][Ps4FboTextureBinding(Target)];

    /* Untyped legacy draws allow the rectangle binding in place of 2D. */
    if (Target == 0u && Tex == NULL)
        Tex = State->TextureUnits[TextureUnit][Ps4FboTexRect];
    return Tex;
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboTextureBaseStorage(PPS4OGL_FBO_STATE State, PPS4OGL_TEXTURE_OBJ Tex)
{
    if (!Tex)
        return NULL;
    if (!Ps4FboIsFlatMipTexture(Tex->Target) && !Ps4FboIsLayeredMipTexture(Tex->Target))
        return &Tex->Level0;
    if (Tex->BaseLevel > Tex->MaxLevel &&
        (!State->CoreProfile || (!Ps4FboIsFlatMipTexture(Tex->Target) && Tex->Target != GL_TEXTURE_1D_ARRAY)))
        return NULL;
    return Ps4FboMipStorage(Tex, Tex->BaseLevel);
}

static PS4OGL_BUFFER_TEXTURE *
Ps4FboBufferTexture(PPS4OGL_FBO_STATE State, ULONG Unit)
{
    PPS4OGL_TEXTURE_OBJ Tex = State->TextureUnits[Unit][Ps4FboTexBuffer];
    return Tex ? &Tex->BufferTexture : &State->DefaultBufferTexture;
}

BOOL
Ps4OglFboGetBufferTexture(
    PPS4OGL_FBO_STATE State, ULONG TextureUnit, PS4OGL_BUFFER_TEXTURE_VIEW *View)
{
    const PS4OGL_BUFFER_TEXTURE *Texture;
    SIZE_T Size;
    BOOL Mapped;
    const UCHAR *Data;

    ZeroMemory(View, sizeof(*View));
    EnterCriticalSection(&State->Share->ObjectsLock);
    Texture = Ps4FboBufferTexture(State, TextureUnit);
    Data = Ps4OglGl3GetTextureBufferData(Texture->Buffer, &Size, &Mapped, NULL);
    if (!Mapped && Data && Texture->Format)
    {
        View->Width = Ps4FboBufferTextureWidth(Size, Texture->Format);
        if (View->Width != 0u)
        {
            View->Buffer = Texture->Buffer;
            Ps4OglGl3RetainTextureBuffer(View->Buffer);
            View->Data = Data;
            View->Bytes = View->Width * Texture->Format->Channels * Texture->Format->ComponentBytes;
            View->Format = Texture->Format->HwFormat;
        }
    }
    LeaveCriticalSection(&State->Share->ObjectsLock);
    if (Mapped)
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "draw mapped texture buffer");
    return !Mapped;
}

VOID
Ps4OglFboMarkTextureUsed(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _In_ GLenum Target,
    _In_ ULONG BoHandle,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring)
{
    PPS4OGL_SURFACE_STORAGE S;
    PPS4OGL_TEXTURE_OBJ Tex;

    if (!State || Fence == 0ULL)
        return;

    if (BoHandle != 0u)
        EnterCriticalSection(&State->Share->ObjectsLock);
    Tex = Ps4FboFindUnitTexture(State, TextureUnit, Target);
    if (BoHandle != 0u && Tex && Tex->MipSnapshot && BoHandle == Tex->MipSnapshot->Storage.BoHandle)
        S = &Tex->MipSnapshot->Storage;
    else if (BoHandle != 0u && BoHandle == State->Share->IncompleteMip.BoHandle)
        S = &State->Share->IncompleteMip;
    else
        S = Ps4FboTextureBaseStorage(State, Tex);
    if (S && (S->LastFenceRing != Ring || S->LastFence < Fence))
    {
        S->LastFence = Fence;
        S->LastFenceRing = Ring;
    }
    if (BoHandle != 0u)
        LeaveCriticalSection(&State->Share->ObjectsLock);
}

BOOL
Ps4OglFboGetBoundTexture(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _In_ GLenum Target,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc,
    _Out_opt_ PPS4OGL_HW_SAMPLER_DESC OutSampler)
{
    PPS4OGL_TEXTURE_OBJ Tex;
    PPS4OGL_SURFACE_STORAGE S;

    if (!State || !OutDesc)
        return FALSE;

    Tex = Ps4FboFindUnitTexture(State, TextureUnit, Target);
    if (!Tex || (Target != 0u && Target != Tex->Target))
        return FALSE;

    if (OutSampler != NULL)
    {
        OutSampler->MinFilter = Tex->MinFilter;
        OutSampler->MagFilter = Tex->MagFilter;
        OutSampler->WrapS = Tex->WrapS;
        OutSampler->WrapT = Tex->WrapT;
        OutSampler->WrapR = Tex->WrapR;
        OutSampler->CompareMode = Tex->CompareMode;
        OutSampler->CompareFunc = Tex->CompareFunc;
        OutSampler->MinLod = Tex->MinLod;
        OutSampler->MaxLod = Tex->MaxLod;
        OutSampler->LodBias = Tex->LodBias;
        OutSampler->BorderColor[0] = Tex->BorderColor[0];
        OutSampler->BorderColor[1] = Tex->BorderColor[1];
        OutSampler->BorderColor[2] = Tex->BorderColor[2];
        OutSampler->BorderColor[3] = Tex->BorderColor[3];
    }

    S = Ps4FboTextureBaseStorage(State, Tex);
    if (!S)
        return FALSE;
    if (S->PendingClear)
        Ps4FboFlushPendingClear(State, S);

    if (!Ps4FboFillDescFromStorage(S, OutDesc))
        return FALSE;

    OutDesc->TexNearest = (Tex->MagFilter == GL_NEAREST ||
                           Tex->MinFilter == GL_NEAREST ||
                           Tex->MinFilter == GL_NEAREST_MIPMAP_NEAREST);
    OutDesc->TexRepeat = (Tex->WrapS == GL_REPEAT || Tex->WrapT == GL_REPEAT);
    return TRUE;
}

BOOL
Ps4OglFboGetBoundTexture2D(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc)
{
    return Ps4OglFboGetBoundTexture(State, TextureUnit, 0u, OutDesc, NULL);
}

VOID
Ps4OglFboSetActiveTextureUnit(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit)
{
    if (!State)
        return;
    if (TextureUnit < PS4OGL_MAX_COMBINED_TEX_UNITS)
        State->ActiveTexUnit = TextureUnit;
}

ULONG
Ps4OglFboGetActiveTextureUnit(
    _In_ PPS4OGL_FBO_STATE State)
{
    return State ? State->ActiveTexUnit : 0u;
}

/* =========================================================================
 * Hardware FBO Clear, ReadPixels, GetIntegerv
 * ========================================================================= */

static BOOL
Ps4FboClearStorage(
    PPS4OGL_FBO_STATE State,
    PPS4OGL_SURFACE_STORAGE S,
    ULONG BaseRow,
    ULONG Argb,
    BOOL UseScissor,
    ULONG ScX,
    ULONG ScY,
    ULONG ScW,
    ULONG ScH,
    ULONG ColorMask)
{
    PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
    BOOL Volume;

    if (!S || S->Width == 0u || S->Height == 0u)
        return FALSE;
    Volume = S->Depth > 1u;

    if (UseScissor)
    {
        if (ScX >= S->Width || ScY >= S->Height || ScW == 0u || ScH == 0u)
            return TRUE;
        if (ScX + ScW > S->Width)  ScW = S->Width - ScX;
        if (ScY + ScH > S->Height) ScH = S->Height - ScY;
    }
    else
    {
        ScX = 0u;
        ScY = 0u;
        ScW = S->Width;
        ScH = S->Height;
    }

    if ((ColorMask & 0xFu) != 0u)
        S->InMipSnapshot = FALSE;
    if (S->BoHandle != 0u && Kmt && Volume && (ColorMask & 0xFu) == 0xFu)
    {
        PS4GPU_ESCAPE_GFX3D_PROG_DRAW Req;
        ZeroMemory(&Req, sizeof(Req));
        Req.RtvBoHandle = S->BoHandle;
        Req.Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
        Req.Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
        Req.Cmd.Op = PS4_3D_OP_CLEAR_RTV;
        Req.Cmd.Size = sizeof(Req.Cmd);
        Req.Cmd.RtvFormat = Ps4FboHasAlphaChannel(S->InternalFormat)
            ? PS4_3D_FMT_B8G8R8A8_UNORM : PS4_3D_FMT_B8G8R8X8_UNORM;
        Req.Cmd.RtvAddress = (ULONGLONG)BaseRow * S->PitchPixels * sizeof(ULONG);
        Req.Cmd.RtvWidth = S->Width;
        Req.Cmd.RtvHeight = S->Height;
        Req.Cmd.RtvPitchBytes = S->PitchPixels * sizeof(ULONG);
        Req.Cmd.ClearColor[0] = ((Argb >> 16) & 0xFFu) / 255.0f;
        Req.Cmd.ClearColor[1] = ((Argb >> 8) & 0xFFu) / 255.0f;
        Req.Cmd.ClearColor[2] = (Argb & 0xFFu) / 255.0f;
        Req.Cmd.ClearColor[3] = (Argb >> 24) / 255.0f;
        if (UseScissor)
        {
            Req.Cmd.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE;
            Req.Cmd.ScissorLeft = ScX;
            Req.Cmd.ScissorRight = ScX + ScW;
            Req.Cmd.ScissorTop = ScY;
            Req.Cmd.ScissorBottom = ScY + ScH;
        }
        if (Ps4KmtGfx3dProgDraw(Kmt, &Req) == 0)
        {
            Ps4FboRecordFence(State, Req.Fence, PS4GPU_RING_GFX);
            S->LastFence = Req.Fence;
            S->LastFenceRing = PS4GPU_RING_GFX;
            return TRUE;
        }
    }

    if (S->BoHandle != 0u && Kmt && !Volume)
    {
        if ((ColorMask & 0xFu) == 0u)
            return TRUE;

        /* Full unscissored clear with all channels enabled -> defer to fuse into next draw CLEAR_FIRST */
        if ((!UseScissor || (ScX == 0u && ScY == 0u && ScW == S->Width && ScH == S->Height)) &&
            (ColorMask & 0xFu) == 0xFu)
        {
            S->PendingClear = TRUE;
            S->PendingClearArgb = Argb;
            return TRUE;
        }

        /* Flush any earlier deferred full clear before partial/masked clear */
        Ps4FboFlushPendingClear(State, S);

        /* Scissored or masked clear -> GFX3D DRAW_BO_EX2 CLEAR_ONLY
         * (KMD orders sDMA0->GFX7 on GPU via WAIT_REG_MEM). */
        {
            PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2 Req;
            ULONG Flags = PS4GPU_DRAW_FLAG_CLEAR_FIRST |
                          PS4GPU_DRAW_FLAG_CLEAR_ONLY |
                          PS4GPU_DRAW_FLAG_Y_UP;
            if (UseScissor)
                Flags |= PS4GPU_DRAW_FLAG_SCISSOR;
            if ((ColorMask & 0xFu) != 0xFu)
                Flags |= PS4GPU_DRAW_FLAG_COLOR_MASK;

            ZeroMemory(&Req, sizeof(Req));
            Req.TargetBoHandle = S->BoHandle;
            Req.TargetWidth = S->Width;
            Req.TargetHeight = S->Height;
            Req.TargetPitchPixels = S->PitchPixels;
            Req.ClearColorArgb = Argb;
            Req.ScissorX = ScX;
            Req.ScissorY = ScY;
            Req.ScissorWidth = ScW;
            Req.ScissorHeight = ScH;
            Req.ColorMask = ColorMask & 0xFu;
            Req.Flags = Flags;
            if (Ps4KmtGfx3dDrawBoEx2(Kmt, &Req) == 0)
            {
                Ps4FboRecordFence(State, Req.Fence, PS4GPU_RING_GFX);
                S->LastFence = Req.Fence;
                S->LastFenceRing = PS4GPU_RING_GFX;
                return TRUE;
            }
        }
    }

    /* CPU fallback clear */
    {
        ULONG WriteMask = 0u;
        ULONG Row, Col;
        ULONG *Base = S->MappedVa ? (ULONG *)S->MappedVa : S->CpuFallback;

        if (ColorMask & 1u) WriteMask |= 0x00FF0000u;
        if (ColorMask & 2u) WriteMask |= 0x0000FF00u;
        if (ColorMask & 4u) WriteMask |= 0x000000FFu;
        if (ColorMask & 8u) WriteMask |= 0xFF000000u;
        if (WriteMask == 0u)
            return TRUE;

        Ps4FboFlushPendingClear(State, S);
        if (!Ps4FboWaitSurfaceFence(State, S))
            return FALSE;
        if (Base)
        {
            for (Row = ScY; Row < ScY + ScH; Row++)
            {
                ULONG *Dst = Base + (SIZE_T)(BaseRow + Row) * S->PitchPixels + ScX;
                if (WriteMask == 0xFFFFFFFFu)
                {
                    for (Col = 0u; Col < ScW; Col++)
                        Dst[Col] = Argb;
                }
                else
                {
                    ULONG KeepMask = ~WriteMask;
                    ULONG Masked = Argb & WriteMask;
                    for (Col = 0u; Col < ScW; Col++)
                        Dst[Col] = (Dst[Col] & KeepMask) | Masked;
                }
            }
            return TRUE;
        }
        if (Volume && Kmt && S->BoHandle != 0u && ScW <= PS4OGL_FBO_MAX_VOLUME_DIM)
        {
            ULONG Line[PS4OGL_FBO_MAX_VOLUME_DIM];
            ULONG Bytes = ScW * sizeof(*Line);
            for (Row = ScY; Row < ScY + ScH; Row++)
            {
                ULONGLONG Offset = ((ULONGLONG)(BaseRow + Row) * S->PitchPixels + ScX) * sizeof(*Line);
                if (WriteMask != 0xFFFFFFFFu && Ps4KmtBoRead(Kmt, S->BoHandle, Offset, Line, Bytes) != 0)
                    return FALSE;
                for (Col = 0u; Col < ScW; Col++)
                    Line[Col] = (WriteMask == 0xFFFFFFFFu ? 0u : (Line[Col] & ~WriteMask)) | (Argb & WriteMask);
                if (Ps4KmtBoWrite(Kmt, S->BoHandle, Offset, Line, Bytes) != 0)
                    return FALSE;
            }
            return TRUE;
        }
    }

    return FALSE;
}

static BOOL
Ps4FboClearFloatStorage(
    PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE S, const GLfloat Color[4], BOOL UseScissor,
    ULONG X, ULONG Y, ULONG W, ULONG H, ULONG ColorMask)
{
    PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
    ULONG Words, Format = Ps4OglFboFloatFormat(S->InternalFormat, &Words);
    ULONG Present = 0xFu, Row, Col, C;
    GLfloat *Line;
    ULONG *Native;
    BOOL Ok = TRUE;

    if (!UseScissor)
    {
        X = Y = 0u;
        W = S->Width;
        H = S->Height;
    }
    if (X >= S->Width || Y >= S->Height || W == 0u || H == 0u)
        return TRUE;
    W = min(W, S->Width - X);
    H = min(H, S->Height - Y);

    if (!Ps4FboHasAlphaChannel(S->InternalFormat))
        Present = Format == PS4_3D_FMT_R32_FLOAT ? 1u :
                  Format == PS4_3D_FMT_R16G16_FLOAT || Format == PS4_3D_FMT_R32G32_FLOAT ? 3u : 7u;
    ColorMask &= Present;
    if (ColorMask == 0u)
        return TRUE;
    S->InMipSnapshot = FALSE;

    if (ColorMask == Present && S->BoHandle != 0u && Kmt)
    {
        PS4GPU_ESCAPE_GFX3D_PROG_DRAW Req;
        ZeroMemory(&Req, sizeof(Req));
        Req.RtvBoHandle = S->BoHandle;
        Req.Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
        Req.Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
        Req.Cmd.Op = PS4_3D_OP_CLEAR_RTV;
        Req.Cmd.Size = sizeof(Req.Cmd);
        Req.Cmd.RtvFormat = Format;
        Req.Cmd.RtvWidth = S->Width;
        Req.Cmd.RtvHeight = S->Height;
        Req.Cmd.RtvPitchBytes = S->PitchPixels * Words * sizeof(ULONG);
        for (C = 0u; C < 4u; ++C)
            Req.Cmd.ClearColor[C] = (Present & (1u << C)) != 0u ? Color[C] : 1.0f;
        Req.Cmd.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE;
        Req.Cmd.ScissorLeft = X;
        Req.Cmd.ScissorRight = X + W;
        Req.Cmd.ScissorTop = Y;
        Req.Cmd.ScissorBottom = Y + H;
        if (Ps4KmtGfx3dProgDraw(Kmt, &Req) == 0)
        {
            Ps4FboRecordFence(State, Req.Fence, PS4GPU_RING_GFX);
            S->LastFence = Req.Fence;
            S->LastFenceRing = PS4GPU_RING_GFX;
            return TRUE;
        }
    }

    /* The clear packet has no channel mask, so merge masked clears on the CPU. */
    Line = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)W * (4u * sizeof(*Line) + Words * sizeof(*Native)));
    if (!Line)
        return FALSE;
    Native = (ULONG *)(Line + (SIZE_T)W * 4u);
    for (Row = Y; Ok && Row < Y + H; ++Row)
    {
        Ok = Ps4FboReadStorageRect(State, S, 0u, X, Row, W, 1u, Native, W * Words);
        if (!Ok)
            break;
        Ps4FboDecodeFloatRow(S->InternalFormat, Native, Line, W);
        for (Col = 0u; Col < W; ++Col)
            for (C = 0u; C < 4u; ++C)
                if ((ColorMask & (1u << C)) != 0u)
                    Line[Col * 4u + C] = Color[C];
        Ps4FboEncodeFloatRow(S->InternalFormat, Line, Native, W);
        Ok = Ps4FboWriteStorageRect(State, S, 0u, X, Row, W, 1u, Native, W * Words);
    }
    HeapFree(GetProcessHeap(), 0, Line);
    return Ok;
}

static BOOL
Ps4FboClearDrawColor(
    PPS4OGL_FBO_STATE State, GLint DrawBufIndex, ULONG Argb, const GLfloat Linear[4], BOOL UseScissor,
    ULONG ScX, ULONG ScY, ULONG ScW, ULONG ScH, ULONG ColorMask)
{
    const PS4OGL_FBO_ATTACH *Att = Ps4FboGetFboDrawAttachment(State, State->DrawFbo, DrawBufIndex);
    PPS4OGL_SURFACE_STORAGE S;
    ULONG Layer, Layers = 1u, BaseRow;

    if (!Att || Att->ObjectName == 0u || (ColorMask & 0xFu) == 0u)
        return TRUE;

    S = Ps4FboResolveAttachmentLayer(State, Att, 0u, &BaseRow);
    if (!S)
        return FALSE;
    if (Ps4OglFboIsSrgbFormat(S->InternalFormat) && Ps4OglIsFramebufferSrgbEnabled())
        Argb = Ps4OglFboEncodeClearSrgb(Argb, Linear);
    if (Att->Layer < 0)
        Layers = Att->Textarget == GL_TEXTURE_CUBE_MAP ? PS4OGL_CUBE_FACES : S->Depth;
    for (Layer = 0u; Layer < Layers; ++Layer)
    {
        if (Layer != 0u)
            S = Ps4FboResolveAttachmentLayer(State, Att, Layer, &BaseRow);
        if (!S)
            return FALSE;
        if (Ps4OglFboFloatFormat(S->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN)
        {
            if (!Ps4FboClearFloatStorage(State, S, Linear, UseScissor, ScX, ScY, ScW, ScH, ColorMask))
                return FALSE;
        }
        else if (!Ps4FboClearStorage(State, S, BaseRow, Argb, UseScissor, ScX, ScY, ScW, ScH, ColorMask))
            return FALSE;
    }
    return TRUE;
}

BOOL
Ps4OglFboPeekDrawPendingClear(
    _In_ PPS4OGL_FBO_STATE State,
    _Out_ PULONG OutClearArgb)
{
    PPS4OGL_SURFACE_STORAGE S;

    if (OutClearArgb)
        *OutClearArgb = 0u;
    if (!State || State->DrawFbo == 0u)
        return FALSE;

    S = Ps4FboGetFboDrawStorage(State, State->DrawFbo, 0, NULL);
    if (S && S->PendingClear)
    {
        if (OutClearArgb)
            *OutClearArgb = S->PendingClearArgb;
        return TRUE;
    }
    return FALSE;
}

VOID
Ps4OglFboClearDrawPendingClear(
    _In_ PPS4OGL_FBO_STATE State)
{
    PPS4OGL_SURFACE_STORAGE S;

    if (!State || State->DrawFbo == 0u)
        return;

    S = Ps4FboGetFboDrawStorage(State, State->DrawFbo, 0, NULL);
    if (S)
        S->PendingClear = FALSE;
}

VOID
Ps4OglFboFlushDrawPendingClear(
    _In_ PPS4OGL_FBO_STATE State)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    GLsizei i;

    if (!State || State->DrawFbo == 0u)
        return;

    Fbo = Ps4FboFindFbo(State, State->DrawFbo, FALSE);
    if (!Fbo)
        return;

    for (i = 0; i < Fbo->DrawBufferCount; i++)
    {
        PPS4OGL_SURFACE_STORAGE S = Ps4FboGetFboDrawStorage(State, State->DrawFbo, i, NULL);
        if (S && S->PendingClear)
            Ps4FboFlushPendingClear(State, S);
    }
}

GLenum
Ps4OglFboClearMaskedStencil(PPS4OGL_FBO_STATE State, const PS4OGL_HW_SURFACE_DESC *Surface,
                           ULONG Left, ULONG Top, ULONG Right, ULONG Bottom, UCHAR Value, UCHAR Mask)
{
    PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
    ULONG Start = Left & ~7u, BandBytes, Band;
    ULONGLONG Plane;
    UCHAR *Tiles;
    GLenum Error = GL_INVALID_OPERATION;

    Right = min(Right, Surface->Width);
    Bottom = min(Bottom, Surface->Height);
    if (Left >= Right || Top >= Bottom || Mask == 0u)
        return GL_NO_ERROR;
    if (!Kmt || !Surface->BoHandle ||
        !Ps4FboWaitFence(State, Surface->LastFenceRing, Surface->LastFence))
        return GL_INVALID_OPERATION;

    BandBytes = (((Right + 7u) & ~7u) - Start) * 8u;
    Tiles = HeapAlloc(GetProcessHeap(), 0, BandBytes);
    if (!Tiles)
        return GL_OUT_OF_MEMORY;

    Plane = Ps4OglStencilPlaneOffset(Surface->PitchPixels, Surface->Height);
    for (Band = Top & ~7u; Band < Bottom; Band += 8u)
    {
        ULONGLONG Offset = Plane + (ULONGLONG)Band * Surface->PitchPixels + Start * 8u;
        ULONG X, Y;
        if (Ps4KmtBoRead(Kmt, Surface->BoHandle, Offset, Tiles, BandBytes) != 0)
            goto Done;
        for (Y = max(Top, Band); Y < min(Bottom, Band + 8u); ++Y)
        {
            for (X = Left; X < Right; ++X)
            {
                ULONG Index = ((X & ~7u) - Start) * 8u + Ps4OglFboDepthMicrotileIndex(X, Y);
                Tiles[Index] = (UCHAR)((Tiles[Index] & ~Mask) | (Value & Mask));
            }
        }
        if (Ps4KmtBoWrite(Kmt, Surface->BoHandle, Offset, Tiles, BandBytes) != 0)
            goto Done;
    }
    Error = GL_NO_ERROR;
Done:
    HeapFree(GetProcessHeap(), 0, Tiles);
    return Error;
}

static GLenum
Ps4FboClearDepthStorage(
    PPS4OGL_FBO_STATE State,
    PPS4OGL_SURFACE_STORAGE S,
    BOOL ClearDepth,
    BOOL ClearStencil,
    GLfloat DepthVal,
    GLuint StencilVal,
    UCHAR StencilMask,
    BOOL UseScissor,
    ULONG ScX,
    ULONG ScY,
    ULONG ScW,
    ULONG ScH)
{
    PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
    PS4GPU_ESCAPE_GFX3D_PROG_DRAW Req;
    ULONG DsvFmt;

    if (!S || S->BoHandle == 0u || S->Width == 0u || S->Height == 0u || !Kmt)
        return GL_INVALID_OPERATION;

    if (UseScissor)
    {
        if (ScX >= S->Width || ScY >= S->Height || !ScW || !ScH)
            return GL_NO_ERROR;
        ScW = min(ScW, S->Width - ScX);
        ScH = min(ScH, S->Height - ScY);
    }
    DsvFmt = Ps4OglFboDepthFormatToPs43d(S->InternalFormat);
    if (ClearStencil && DsvFmt != (ULONG)PS4_3D_FMT_D24_UNORM_S8_UINT)
        return GL_INVALID_OPERATION;
    if (ClearStencil && StencilMask != 0xFFu)
    {
        PS4OGL_HW_SURFACE_DESC Surface;
        GLenum Error;
        /* The stock clear packet always enables all eight stencil bits. */
        if (!Ps4FboDescribeStorage(S, &Surface))
            return GL_INVALID_OPERATION;
        Error = Ps4OglFboClearMaskedStencil(State, &Surface,
                 UseScissor ? ScX : 0u, UseScissor ? ScY : 0u,
                 UseScissor ? ScX + ScW : S->Width, UseScissor ? ScY + ScH : S->Height,
                 (UCHAR)StencilVal, StencilMask);
        if (Error != GL_NO_ERROR)
            return Error;
        ClearStencil = FALSE;
        if (!ClearDepth)
            return GL_NO_ERROR;
    }

    ZeroMemory(&Req, sizeof(Req));
    Req.DsvBoHandle = S->BoHandle;
    Req.Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Req.Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Req.Cmd.Op = PS4_3D_OP_CLEAR_DSV;
    Req.Cmd.Size = (ULONG)sizeof(PS4_WDDM_3D_CMD);
    Req.Cmd.DsvAddress = 0ULL;
    Req.Cmd.DsvFormat = DsvFmt;
    Req.Cmd.DsvWidth = S->Width;
    Req.Cmd.DsvHeight = S->Height;
    Req.Cmd.DsvPitchBytes = S->PitchPixels * 4u;
    Req.Cmd.ClearDepth = DepthVal;
    Req.Cmd.ClearStencil = StencilVal & 0xFFu;
    Req.Cmd.ClearFlags = (ClearDepth ? PS4_3D_CLEAR_DEPTH : 0UL) |
                         (ClearStencil ? PS4_3D_CLEAR_STENCIL : 0UL);
    if (UseScissor)
    {
        /* FBO memory is bottom-up, matching OpenGL scissor Y directly */
        Req.Cmd.DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
        Req.Cmd.ScissorLeft = (LONG)ScX;
        Req.Cmd.ScissorTop = (LONG)ScY;
        Req.Cmd.ScissorRight = (LONG)(ScX + ScW);
        Req.Cmd.ScissorBottom = (LONG)(ScY + ScH);
    }

    if (Ps4KmtGfx3dProgDraw(Kmt, &Req) == 0)
    {
        Ps4FboRecordFence(State, Req.Fence, PS4GPU_RING_GFX);
        S->LastFence = Req.Fence;
        S->LastFenceRing = PS4GPU_RING_GFX;
        return GL_NO_ERROR;
    }
    return GL_INVALID_OPERATION;
}

static void
Ps4FboClearNamedDepthStencil(PPS4OGL_FBO_STATE State, PS4OGL_FRAMEBUFFER_OBJ *Fbo,
                            BOOL Depth, BOOL Stencil, GLfloat DepthValue, GLuint StencilValue,
                            UCHAR StencilMask, BOOL UseScissor, ULONG X, ULONG Y,
                            ULONG W, ULONG H, const char *Where)
{
    PPS4OGL_SURFACE_STORAGE Z = Depth ? Ps4FboResolveAttachmentStorage(State, &Fbo->Depth) : NULL;
    PPS4OGL_SURFACE_STORAGE S = Stencil && StencilMask != 0u
        ? Ps4FboResolveAttachmentStorage(State, &Fbo->Stencil) : NULL;
    GLenum Error = GL_NO_ERROR;

    if (Z)
        Error = Ps4FboClearDepthStorage(State, Z, TRUE, Z == S, DepthValue,
                                        StencilValue, StencilMask, UseScissor, X, Y, W, H);
    if (Error == GL_NO_ERROR && S && S != Z)
        Error = Ps4FboClearDepthStorage(State, S, FALSE, TRUE, DepthValue,
                                        StencilValue, StencilMask, UseScissor, X, Y, W, H);
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, Where);
}

BOOL
Ps4OglFboHandleClear(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLbitfield Mask)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    ULONG Argb = 0xFF000000u;
    GLint ScX = 0, ScY = 0;
    GLsizei ScW = 0, ScH = 0;
    BOOL UseScissor = FALSE;
    GLsizei i;

    if (!State || State->DrawFbo == 0u)
        return FALSE;

    if (Ps4OglFboCheckFramebufferStatus(State, GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_FRAMEBUFFER_OPERATION, "glClear");
        return TRUE;
    }

    Fbo = Ps4FboFindFbo(State, State->DrawFbo, FALSE);
    if (!Fbo)
        return TRUE;

    if (State->Host.GetScissor)
        UseScissor = State->Host.GetScissor(State->Host.Context, &ScX, &ScY, &ScW, &ScH);

    if (UseScissor)
    {
        if (ScW <= 0 || ScH <= 0)
            return TRUE;
        if (ScX < 0) { ScW += ScX; ScX = 0; }
        if (ScY < 0) { ScH += ScY; ScY = 0; }
        if (ScW <= 0 || ScH <= 0)
            return TRUE;
    }

    if ((Mask & GL_COLOR_BUFFER_BIT) != 0u)
    {
        GLfloat Linear[4] = {0};
        if (State->Host.GetClearColor)
            State->Host.GetClearColor(State->Host.Context, &Argb, Linear);
        for (i = 0; i < Fbo->DrawBufferCount && i < PS4OGL_FBO_MAX_COLOR_ATTACH; i++)
        {
            ULONG ColorMask = State->Host.GetColorMask
                ? (State->Host.GetColorMask(State->Host.Context, (GLuint)i) & 0xFu) : 0xFu;
            if (!Ps4FboClearDrawColor(State, i, Argb, Linear, UseScissor,
                                     (ULONG)ScX, (ULONG)ScY, (ULONG)ScW, (ULONG)ScH, ColorMask))
                State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glClear");
        }
    }

    if ((Mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) != 0u)
    {
        GLfloat DepthVal = 1.0f;
        GLuint StencilVal = 0u;
        BOOL DepthMask = TRUE;
        ULONG StencilMask = 0xFFu;

        if (State->Host.GetClearDepthStencil)
            State->Host.GetClearDepthStencil(State->Host.Context, &DepthVal, &StencilVal,
                                             &DepthMask, &StencilMask);
        Ps4FboClearNamedDepthStencil(State, Fbo, (Mask & GL_DEPTH_BUFFER_BIT) != 0u && DepthMask,
                                     (Mask & GL_STENCIL_BUFFER_BIT) != 0u, DepthVal, StencilVal,
                                     (UCHAR)StencilMask, UseScissor, (ULONG)ScX,
                                     (ULONG)ScY, (ULONG)ScW, (ULONG)ScH, "glClear");
    }
    return TRUE;
}

typedef struct _PS4OGL_VOLUME_PIXELS
{
    size_t RowStride;
    size_t SliceStride;
    size_t Skip;
    size_t Span;
} PS4OGL_VOLUME_PIXELS;

static BOOL
Ps4FboVolumePixelLayout(
    const PS4OGL_FBO_STATE *State, BOOL Unpack, GLenum Target, ULONG W, ULONG H, ULONG D, ULONG Bpp,
    PS4OGL_VOLUME_PIXELS *Layout)
{
    BOOL Volume = Ps4FboIsVolumeTexture(Target);
    BOOL OneDim = Target == GL_TEXTURE_1D;
    size_t RowLength = OneDim ? 0u : (Unpack ? State->UnpackRowLength : State->PackRowLength);
    size_t ImageHeight = Volume ? (Unpack ? State->UnpackImageHeight : State->PackImageHeight) : 0u;
    size_t Alignment = OneDim ? 1u : (Unpack ? State->UnpackAlignment : State->PackAlignment);
    size_t SkipPixels = Unpack ? State->UnpackSkipPixels : State->PackSkipPixels;
    size_t SkipRows = OneDim ? 0u : (Unpack ? State->UnpackSkipRows : State->PackSkipRows);
    size_t SkipImages = Volume ? (Unpack ? State->UnpackSkipImages : State->PackSkipImages) : 0u;
    size_t Raw, Rows, Slices, RowBytes;

    if (FAILED(SizeTMult(RowLength != 0 ? RowLength : W, Bpp, &Raw)) ||
        FAILED(SizeTAdd(Raw, Alignment - 1u, &Raw)))
        return FALSE;
    Layout->RowStride = Raw & ~(Alignment - 1u);
    return SUCCEEDED(SizeTMult(Layout->RowStride, ImageHeight != 0 ? ImageHeight : H, &Layout->SliceStride)) &&
           SUCCEEDED(SizeTMult(SkipPixels, Bpp, &Raw)) &&
           SUCCEEDED(SizeTMult(SkipRows, Layout->RowStride, &Rows)) &&
           SUCCEEDED(SizeTMult(SkipImages, Layout->SliceStride, &Slices)) &&
           SUCCEEDED(SizeTAdd(Raw, Rows, &Raw)) &&
           SUCCEEDED(SizeTAdd(Raw, Slices, &Layout->Skip)) &&
           SUCCEEDED(SizeTMult(H - 1u, Layout->RowStride, &Rows)) &&
           SUCCEEDED(SizeTMult(D - 1u, Layout->SliceStride, &Slices)) &&
           SUCCEEDED(SizeTAdd(Rows, Slices, &Raw)) &&
           SUCCEEDED(SizeTMult(W, Bpp, &RowBytes)) &&
           SUCCEEDED(SizeTAdd(Raw, RowBytes, &Layout->Span));
}

static VOID
Ps4FboSwapPixelElements(UCHAR *Data, SIZE_T Bytes, ULONG Unit)
{
    SIZE_T Offset;
    ULONG I;

    for (Offset = 0; Offset < Bytes; Offset += Unit)
    {
        for (I = 0; I < Unit / 2u; ++I)
        {
            UCHAR Temp = Data[Offset + I];
            Data[Offset + I] = Data[Offset + Unit - 1u - I];
            Data[Offset + Unit - 1u - I] = Temp;
        }
    }
}

static GLenum
Ps4FboValidateCoreColorRead(GLenum Format, GLenum Type)
{
    switch (Format)
    {
        case GL_RED:
        case GL_GREEN:
        case GL_BLUE:
        case GL_ALPHA:
        case GL_RG:
        case GL_RGB:
        case GL_BGR:
        case GL_RGBA:
        case GL_BGRA:
            break;
        case GL_RED_INTEGER:
        case GL_GREEN_INTEGER:
        case GL_BLUE_INTEGER:
        case GL_RG_INTEGER:
        case GL_RGB_INTEGER:
        case GL_BGR_INTEGER:
        case GL_RGBA_INTEGER:
        case GL_BGRA_INTEGER:
            /* The color readback path only exposes normalized BGRA8 attachments. */
            return GL_INVALID_OPERATION;
        default:
            return GL_INVALID_ENUM;
    }

    switch (Type)
    {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:
        case GL_SHORT:
        case GL_UNSIGNED_SHORT:
        case GL_INT:
        case GL_UNSIGNED_INT:
        case GL_FLOAT:
        case GL_HALF_FLOAT:
            return GL_NO_ERROR;
        case GL_UNSIGNED_BYTE_3_3_2:
        case GL_UNSIGNED_BYTE_2_3_3_REV:
        case GL_UNSIGNED_SHORT_5_6_5:
        case GL_UNSIGNED_SHORT_5_6_5_REV:
        case GL_UNSIGNED_INT_10F_11F_11F_REV:
        case GL_UNSIGNED_INT_5_9_9_9_REV:
            return Format == GL_RGB ? GL_NO_ERROR : GL_INVALID_OPERATION;
        case GL_UNSIGNED_SHORT_4_4_4_4:
        case GL_UNSIGNED_SHORT_4_4_4_4_REV:
        case GL_UNSIGNED_SHORT_5_5_5_1:
        case GL_UNSIGNED_SHORT_1_5_5_5_REV:
        case GL_UNSIGNED_INT_8_8_8_8:
        case GL_UNSIGNED_INT_8_8_8_8_REV:
        case GL_UNSIGNED_INT_10_10_10_2:
        case GL_UNSIGNED_INT_2_10_10_10_REV:
            return (Format == GL_RGBA || Format == GL_BGRA) ? GL_NO_ERROR : GL_INVALID_OPERATION;
        case GL_UNSIGNED_INT_24_8:
        case GL_FLOAT_32_UNSIGNED_INT_24_8_REV:
            return GL_INVALID_OPERATION;
        default:
            return GL_INVALID_ENUM;
    }
}

static GLenum
Ps4FboReadFloatImage(
    PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE S, ULONG X, ULONG Y, ULONG W, ULONG H,
    GLenum Format, GLenum Type, UCHAR *Client, SIZE_T RowStride);

BOOL
Ps4OglFboHandleReadPixels(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLint X,
    _In_ GLint Y,
    _In_ GLsizei Width,
    _In_ GLsizei Height,
    _In_ GLenum Format,
    _In_ GLenum Type,
    _Out_ GLvoid *Pixels)
{
    PPS4OGL_SURFACE_STORAGE S = NULL;
    PS4OGL_HW_SURFACE_DESC DefDesc = {0};
    PS4OGL_VOLUME_PIXELS Pack;
    PPS4KMT_DEVICE Kmt = NULL;
    BOOL IsDefault, UsePbo, DefaultClient, ReadFront = FALSE;
    ULONG Bpp, Unit;
    ULONG ReadMask = ~0u, ReadFill = 0u;
    size_t Offset, End, RowBytes, NativeBytes, AllocBytes;
    ULONG SurfW = 0u, SurfH = 0u, BaseRow = 0u;
    ULONG *TmpBgra;
    const ULONG *Drawable = NULL;
    UCHAR *PackRow, *OutBase;
    GLint CopyX0, CopyY0, CopyX1, CopyY1, Row;

    if (!State)
        return FALSE;
    UsePbo = State->Host.IsPboBound && State->Host.IsPboBound(State->Host.Context, FALSE);
    IsDefault = State->ReadFbo == 0u;
    DefaultClient = IsDefault && !UsePbo;
    if (DefaultClient && !State->CoreProfile)
        return FALSE;

    if (Width < 0 || Height < 0)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glReadPixels");
        return TRUE;
    }
    if (State->CoreProfile)
    {
        GLenum Error = Ps4FboValidateCoreColorRead(Format, Type);
        if (Error != GL_NO_ERROR)
        {
            State->Host.SetError(State->Host.Context, Error, "glReadPixels(color format/type)");
            return TRUE;
        }
    }

    if (IsDefault)
    {
        if (State->DefaultReadBuffer == GL_NONE)
            goto invalid_operation;
        ReadFront = Ps4FboReadsFrontColor(State);
        if (DefaultClient && State->DoubleBuffered && !ReadFront && State->DefaultReadBuffer != GL_BACK &&
            State->DefaultReadBuffer != GL_BACK_LEFT)
            return FALSE;
    }
    else
    {
        if (Ps4OglFboCheckFramebufferStatus(State, GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_FRAMEBUFFER_OPERATION, "glReadPixels");
            return TRUE;
        }
        S = Ps4FboGetFboReadStorage(State, State->ReadFbo, &BaseRow);
        if (!S || S->Width == 0u || S->Height == 0u)
            goto invalid_operation;
        SurfW = S->Width;
        SurfH = S->Height;
        if (State->CoreProfile)
            Ps4FboGetColorReadMask(S->InternalFormat, &ReadMask, &ReadFill);
    }

    if (Width == 0 || Height == 0)
        return TRUE;

    Bpp = Ps4FboBytesPerPixel(Format, Type);
    Unit = Ps4FboBytesPerPixel(GL_RED, Type);
    if (!Ps4FboVolumePixelLayout(State, FALSE, GL_TEXTURE_2D, Width, Height, 1, Bpp, &Pack) ||
        FAILED(SizeTAdd((SIZE_T)(UINT_PTR)Pixels, Pack.Skip, &Offset)) ||
        FAILED(SizeTAdd(Offset, Pack.Span, &End)))
        goto invalid_operation;

    if (UsePbo)
    {
        if (!State->Host.GetPboPtr || (UINT_PTR)Pixels % Unit != 0u)
            goto invalid_operation;
        OutBase = State->Host.GetPboPtr(State->Host.Context, FALSE, Offset, Pack.Span);
        if (!OutBase)
            goto invalid_operation;
    }
    else if (Pixels)
    {
        OutBase = (UCHAR *)(UINT_PTR)Offset;
    }
    else
    {
        return TRUE;
    }

    if (ReadFront)
    {
        if (!State->Host.GetFrontColorReadback ||
            !State->Host.GetFrontColorReadback(State->Host.Context, &DefDesc, &Drawable))
            goto invalid_operation;
        if (DefDesc.BoHandle != 0u)
        {
            Kmt = Ps4FboGetKmt(State);
            if (!Kmt || !Ps4FboWaitFence(State, DefDesc.LastFenceRing, DefDesc.LastFence))
                goto invalid_operation;
        }
        SurfW = DefDesc.Width;
        SurfH = DefDesc.Height;
    }
    else if (DefaultClient)
    {
        if (!State->Host.GetDefaultColorReadback ||
            !(Drawable = State->Host.GetDefaultColorReadback(State->Host.Context, &SurfW, &SurfH)))
            goto invalid_operation;
    }
    else if (IsDefault)
    {
        Kmt = Ps4FboGetKmt(State);
        if (!Kmt || !State->Host.GetDefaultFb ||
            !State->Host.GetDefaultFb(State->Host.Context, &DefDesc) || DefDesc.BoHandle == 0u)
            goto invalid_operation;
        if (State->Host.FlushDefaultFb)
            State->Host.FlushDefaultFb(State->Host.Context, TRUE);
        SurfW = DefDesc.Width;
        SurfH = DefDesc.Height;
    }
    else
    {
        Ps4FboFlushPendingClear(State, S);
    }

    CopyX0 = max(X, 0);
    CopyY0 = max(Y, 0);
    CopyX1 = (GLint)min((LONGLONG)X + Width, (LONGLONG)SurfW);
    CopyY1 = (GLint)min((LONGLONG)Y + Height, (LONGLONG)SurfH);

    if (S && Ps4OglFboFloatFormat(S->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN)
    {
        GLenum Error = GL_NO_ERROR;
        if (CopyX1 > CopyX0 && CopyY1 > CopyY0)
            Error = Ps4FboReadFloatImage(State, S, CopyX0, CopyY0, CopyX1 - CopyX0, CopyY1 - CopyY0, Format, Type,
                                         OutBase + (SIZE_T)(CopyY0 - Y) * Pack.RowStride + (SIZE_T)(CopyX0 - X) * Bpp,
                                         Pack.RowStride);
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glReadPixels(float)");
        return TRUE;
    }

    if (FAILED(SizeTMult(Width, Bpp, &RowBytes)) ||
        FAILED(SizeTMult(Width, sizeof(*TmpBgra), &NativeBytes)) ||
        FAILED(SizeTMult(NativeBytes, Height, &NativeBytes)) ||
        FAILED(SizeTAdd(NativeBytes, RowBytes, &AllocBytes)) ||
        !(TmpBgra = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, AllocBytes)))
    {
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glReadPixels");
        return TRUE;
    }
    PackRow = (UCHAR *)TmpBgra + NativeBytes;

    if (CopyX1 > CopyX0 && CopyY1 > CopyY0)
    {
        if (Drawable != NULL)
        {
            SIZE_T CopyBytes = (SIZE_T)(CopyX1 - CopyX0) * sizeof(*Drawable);
            for (Row = CopyY0; Row < CopyY1; ++Row)
            {
                memcpy(TmpBgra + (SIZE_T)(Row - Y) * (ULONG)Width + (ULONG)(CopyX0 - X),
                       Drawable + (SIZE_T)Row * SurfW + (ULONG)CopyX0, CopyBytes);
            }
        }
        else if (IsDefault && DefDesc.BoHandle != 0u)
        {
            ULONG CopyW = (ULONG)(CopyX1 - CopyX0);
            ULONG CopyH = (ULONG)(CopyY1 - CopyY0);
            ULONG MemTopY = SurfH - (ULONG)CopyY1;
            ULONG StagingPitch = Ps4FboAlignPitch(CopyW);
            ULONGLONG StagingBytes = (ULONGLONG)StagingPitch * (ULONGLONG)CopyH * 4ULL;
            PPS4OGL_FBO_STAGING_SLOT StageSlot;
            BOOL ReadOk = FALSE;

            StageSlot = Ps4FboAcquireStagingSlot(State, Kmt, StagingBytes);
            if (StageSlot != NULL)
            {
                PS4GPU_ESCAPE_BLT_2D Blt;
                ZeroMemory(&Blt, sizeof(Blt));
                Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
                Blt.DstBoHandle = StageSlot->Bo.Handle;
                Blt.SrcBoHandle = DefDesc.BoHandle;
                Blt.DstPitchBytes = StagingPitch * 4u;
                Blt.SrcPitchBytes = DefDesc.PitchPixels * 4u;
                Blt.DstX = 0u;
                Blt.DstY = 0u;
                Blt.SrcX = (ULONG)CopyX0;
                Blt.SrcY = MemTopY;
                Blt.Width = CopyW;
                Blt.Height = CopyH;
                Blt.BytesPerPixel = 4u;
                Blt.WaitIdle = 1u;
                if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
                {
                    const ULONG *Stage = (const ULONG *)StageSlot->Va;
                    ULONG R;
                    StageSlot->LastFence = 0ULL;
                    for (R = 0u; R < CopyH; R++)
                    {
                        /* Top-down MemTopY+R corresponds to GL Y = CopyY1 - 1 - R */
                        ULONG GlDstRow = (ULONG)((CopyY1 - 1 - (GLint)R) - Y);
                        memcpy(TmpBgra + (SIZE_T)GlDstRow * (ULONG)Width + (ULONG)(CopyX0 - X),
                               Stage + (SIZE_T)R * StagingPitch,
                               (SIZE_T)CopyW * 4u);
                    }
                    ReadOk = TRUE;
                }
            }

            if (!ReadOk)
            {
                for (Row = CopyY0; Row < CopyY1; Row++)
                {
                    ULONG MemY = SurfH - 1u - (ULONG)Row;
                    ULONGLONG Off = ((ULONGLONG)MemY * DefDesc.PitchPixels + (ULONG)CopyX0) * 4ULL;
                    if (Ps4KmtBoRead(Kmt, DefDesc.BoHandle, Off,
                                     TmpBgra + (SIZE_T)(Row - Y) * (ULONG)Width + (ULONG)(CopyX0 - X),
                                     CopyW * 4u) != 0)
                    {
                        HeapFree(GetProcessHeap(), 0, TmpBgra);
                        goto invalid_operation;
                    }
                }
            }
        }
        else if (!IsDefault && !Ps4FboReadStorageRect(State, S, BaseRow,
                                       (ULONG)CopyX0, (ULONG)CopyY0,
                                       (ULONG)(CopyX1 - CopyX0), (ULONG)(CopyY1 - CopyY0),
                                       TmpBgra + (SIZE_T)(CopyY0 - Y) * (ULONG)Width + (ULONG)(CopyX0 - X),
                                       (ULONG)Width))
        {
            HeapFree(GetProcessHeap(), 0, TmpBgra);
            goto invalid_operation;
        }
    }

    for (Row = 0; Row < Height; Row++)
    {
        ULONG *NativeRow = TmpBgra + (SIZE_T)Row * (ULONG)Width;
        if (ReadMask != ~0u)
            Ps4FboMaskColorRow(NativeRow, NativeRow, Width, ReadMask, ReadFill);
        Ps4FboPackRowFromBgra(NativeRow, PackRow, Width, Format, Type);
        if (State->PackSwapBytes && Unit > 1u)
            Ps4FboSwapPixelElements(PackRow, RowBytes, Unit);
        memcpy(OutBase + (SIZE_T)Row * Pack.RowStride, PackRow, RowBytes);
    }
    HeapFree(GetProcessHeap(), 0, TmpBgra);
    return TRUE;

invalid_operation:
    State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glReadPixels");
    return TRUE;
}

BOOL
Ps4OglFboHandleGetIntegerv(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLenum Pname,
    _Out_ GLint *Params)
{
    PPS4OGL_TEXTURE_OBJ *Bindings;
    if (!State || !Params)
        return FALSE;
    Bindings = State->TextureUnits[State->ActiveTexUnit];

    switch (Pname)
    {
        case GL_DRAW_FRAMEBUFFER_BINDING:
            *Params = (GLint)State->DrawFbo;
            return TRUE;
        case GL_READ_FRAMEBUFFER_BINDING:
            *Params = (GLint)State->ReadFbo;
            return TRUE;
        case GL_RENDERBUFFER_BINDING:
            *Params = State->BoundRbo ? (GLint)State->BoundRbo->Id : 0;
            return TRUE;
        case GL_MAX_RENDERBUFFER_SIZE:
            *Params = (GLint)PS4OGL_FBO_MAX_DIM;
            return TRUE;
        case GL_MAX_COLOR_ATTACHMENTS:
            *Params = (GLint)PS4OGL_FBO_MAX_COLOR_ATTACH;
            return TRUE;
        case GL_MAX_DRAW_BUFFERS:
            *Params = (GLint)PS4OGL_FBO_MAX_COLOR_ATTACH;
            return TRUE;
        case GL_MAX_SAMPLES:
        case GL_MAX_COLOR_TEXTURE_SAMPLES:
        case GL_MAX_DEPTH_TEXTURE_SAMPLES:
        case GL_MAX_INTEGER_SAMPLES:
            *Params = PS4OGL_FBO_MAX_SAMPLES;
            return TRUE;
        case GL_SAMPLE_BUFFERS:
        case GL_SAMPLES:
            *Params = 0;
            return TRUE;
        case GL_TEXTURE_BINDING_1D:
            *Params = Bindings[Ps4FboTex1D] ? (GLint)Bindings[Ps4FboTex1D]->Id : 0;
            return TRUE;
        case GL_TEXTURE_BINDING_2D:
            *Params = Bindings[Ps4FboTex2D] ? (GLint)Bindings[Ps4FboTex2D]->Id : 0;
            return TRUE;
        case GL_TEXTURE_BINDING_3D:
            *Params = Bindings[Ps4FboTex3D] ? (GLint)Bindings[Ps4FboTex3D]->Id : 0;
            return TRUE;
        case GL_TEXTURE_BINDING_CUBE_MAP:
            *Params = Bindings[Ps4FboTexCube] ? (GLint)Bindings[Ps4FboTexCube]->Id : 0;
            return TRUE;
        case GL_TEXTURE_BINDING_1D_ARRAY:
            *Params = Bindings[Ps4FboTex1DArray] ? (GLint)Bindings[Ps4FboTex1DArray]->Id : 0;
            return TRUE;
        case GL_TEXTURE_BINDING_2D_ARRAY:
            *Params = Bindings[Ps4FboTex2DArray] ? (GLint)Bindings[Ps4FboTex2DArray]->Id : 0;
            return TRUE;
        case GL_TEXTURE_BINDING_RECTANGLE:
            *Params = Bindings[Ps4FboTexRect] ? (GLint)Bindings[Ps4FboTexRect]->Id : 0;
            return TRUE;
        case GL_TEXTURE_BINDING_BUFFER:
            *Params = Bindings[Ps4FboTexBuffer] ? (GLint)Bindings[Ps4FboTexBuffer]->Id : 0;
            return TRUE;
        case GL_TEXTURE_BINDING_2D_MULTISAMPLE:
            *Params = Bindings[Ps4FboTex2DMs] ? (GLint)Bindings[Ps4FboTex2DMs]->Id : 0;
            return TRUE;
        case GL_TEXTURE_BINDING_2D_MULTISAMPLE_ARRAY:
            *Params = Bindings[Ps4FboTex2DMsArray] ? (GLint)Bindings[Ps4FboTex2DMsArray]->Id : 0;
            return TRUE;
        case GL_UNPACK_ALIGNMENT:
            *Params = State->UnpackAlignment;
            return TRUE;
        case GL_UNPACK_ROW_LENGTH:
            *Params = State->UnpackRowLength;
            return TRUE;
        case GL_UNPACK_SKIP_PIXELS:
            *Params = State->UnpackSkipPixels;
            return TRUE;
        case GL_UNPACK_SKIP_ROWS:
            *Params = State->UnpackSkipRows;
            return TRUE;
        case GL_UNPACK_IMAGE_HEIGHT:
            *Params = State->UnpackImageHeight;
            return TRUE;
        case GL_UNPACK_SKIP_IMAGES:
            *Params = State->UnpackSkipImages;
            return TRUE;
        case GL_PACK_ALIGNMENT:
            *Params = State->PackAlignment;
            return TRUE;
        case GL_PACK_ROW_LENGTH:
            *Params = State->PackRowLength;
            return TRUE;
        case GL_PACK_SKIP_PIXELS:
            *Params = State->PackSkipPixels;
            return TRUE;
        case GL_PACK_SKIP_ROWS:
            *Params = State->PackSkipRows;
            return TRUE;
        case GL_PACK_IMAGE_HEIGHT:
            *Params = State->PackImageHeight;
            return TRUE;
        case GL_PACK_SKIP_IMAGES:
            *Params = State->PackSkipImages;
            return TRUE;
        case GL_ACTIVE_TEXTURE:
            *Params = (GLint)(GL_TEXTURE0 + State->ActiveTexUnit);
            return TRUE;
        case GL_DRAW_BUFFER:
            if (State->DrawFbo == 0u)
            {
                *Params = (GLint)State->DefaultDrawBuffers[0];
            }
            else
            {
                PPS4OGL_FRAMEBUFFER_OBJ Fbo = Ps4FboFindFbo(State, State->DrawFbo, FALSE);
                *Params = Fbo ? (GLint)Fbo->DrawBuffers[0] : (GLint)GL_NONE;
            }
            return TRUE;
        case GL_READ_BUFFER:
            if (State->ReadFbo == 0u)
            {
                *Params = (GLint)State->DefaultReadBuffer;
            }
            else
            {
                PPS4OGL_FRAMEBUFFER_OBJ Fbo = Ps4FboFindFbo(State, State->ReadFbo, FALSE);
                *Params = Fbo ? (GLint)Fbo->ReadBuffer : (GLint)GL_NONE;
            }
            return TRUE;
        default:
            if (Pname >= GL_DRAW_BUFFER0 &&
                Pname < GL_DRAW_BUFFER0 + PS4OGL_FBO_MAX_COLOR_ATTACH)
            {
                ULONG Idx = (ULONG)(Pname - GL_DRAW_BUFFER0);
                if (State->DrawFbo == 0u)
                {
                    *Params = (GLint)State->DefaultDrawBuffers[Idx];
                }
                else
                {
                    PPS4OGL_FRAMEBUFFER_OBJ Fbo = Ps4FboFindFbo(State, State->DrawFbo, FALSE);
                    *Params = (Fbo && (GLsizei)Idx < Fbo->DrawBufferCount)
                              ? (GLint)Fbo->DrawBuffers[Idx] : (GLint)GL_NONE;
                }
                return TRUE;
            }
            return FALSE;
    }
}

/* =========================================================================
 * GL 1.1+ Texture & PixelStore Entry Points
 * ========================================================================= */

void APIENTRY
Ps4OglFbo_glGenTextures(GLsizei n, GLuint *textures)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    GLsizei i;

    if (!State || n <= 0 || !textures)
        return;

    EnterCriticalSection(&State->Share->ObjectsLock);
    for (i = 0; i < n; i++)
    {
        GLuint Id;
        do
        {
            Id = State->Share->NextTexId++;
        } while (Id == 0u || Ps4FboFindTexLocked(State, Id, FALSE) != NULL);
        if (!Ps4FboFindTexLocked(State, Id, TRUE))
            break;
        textures[i] = Id;
    }
    LeaveCriticalSection(&State->Share->ObjectsLock);
    if (i < n)
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glGenTextures");
}

void APIENTRY
Ps4OglFbo_glDeleteTextures(GLsizei n, const GLuint *textures)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    GLsizei i;
    ULONG u, j;

    if (!State || n <= 0 || !textures)
        return;

    EnterCriticalSection(&State->Share->ObjectsLock);
    for (i = 0; i < n; i++)
    {
        GLuint Id = textures[i];
        PPS4OGL_TEXTURE_OBJ T;
        T = Ps4FboFindTexLocked(State, Id, FALSE);
        if (!T)
            continue;

        for (u = 0u; u < PS4OGL_MAX_COMBINED_TEX_UNITS; u++)
        {
            for (j = 0u; j < Ps4FboTextureBindingCount; ++j)
            {
                if (State->TextureUnits[u][j] == T)
                {
                    State->TextureUnits[u][j] = NULL;
                    Ps4FboReleaseTextureLocked(State, T);
                }
            }
        }
        Ps4FboDetachBoundObject(State, GL_TEXTURE, (ULONG)(T - State->Share->Textures) + 1u);
        T->NameDeleted = TRUE;
        if (T->RetainCount == 0u)
        {
            Ps4FboFreeTextureStorage(State, T);
            T->Used = FALSE;
        }
    }
    LeaveCriticalSection(&State->Share->ObjectsLock);
}

void APIENTRY
Ps4OglFbo_glBindTexture(GLenum target, GLuint texture)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ *Slot, T = NULL;

    if (!State)
        return;
    if (Ps4FboIsMultisampleProxy(target))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glBindTexture");
        return;
    }

    Slot = &State->TextureUnits[State->ActiveTexUnit][Ps4FboTextureBinding(target)];

    EnterCriticalSection(&State->Share->ObjectsLock);
    if (texture != 0u)
    {
        T = Ps4FboFindTexLocked(State, texture, TRUE);
        if (!T)
        {
            LeaveCriticalSection(&State->Share->ObjectsLock);
            State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glBindTexture");
            return;
        }
        if (T->Target != 0u && T->Target != target &&
            (T->Target == GL_TEXTURE_BUFFER || target == GL_TEXTURE_BUFFER ||
             T->Target == GL_TEXTURE_1D || target == GL_TEXTURE_1D ||
             Ps4FboIsMultisampleTexture(T->Target) || Ps4FboIsMultisampleTexture(target) ||
             (State->CoreProfile && (T->Target == GL_TEXTURE_CUBE_MAP || target == GL_TEXTURE_CUBE_MAP)) ||
             Ps4FboIsLayeredMipTexture(T->Target) || Ps4FboIsLayeredMipTexture(target)))
        {
            LeaveCriticalSection(&State->Share->ObjectsLock);
            State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBindTexture");
            return;
        }
        T->EverBound = TRUE;
        if (T->Target == 0u)
        {
            T->Target = target;
            if (target == GL_TEXTURE_RECTANGLE)
            {
                T->MinFilter = GL_LINEAR;
                T->WrapS = T->WrapT = T->WrapR = GL_CLAMP_TO_EDGE;
            }
        }
        T->RetainCount++;
    }
    if (*Slot)
        Ps4FboReleaseTextureLocked(State, *Slot);
    *Slot = T;
    LeaveCriticalSection(&State->Share->ObjectsLock);
}

GLboolean APIENTRY
Ps4OglFbo_glIsTexture(GLuint texture)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ T;
    GLboolean Found;

    if (!State || texture == 0u)
        return GL_FALSE;
    EnterCriticalSection(&State->Share->ObjectsLock);
    T = Ps4FboFindTexLocked(State, texture, FALSE);
    Found = (T && T->EverBound) ? GL_TRUE : GL_FALSE;
    LeaveCriticalSection(&State->Share->ObjectsLock);
    return Found;
}

typedef struct _PS4OGL_UNPACK_SOURCE
{
    const UCHAR *Data;
    size_t RowStride, RowBytes;
    ULONG SwapUnit;
} PS4OGL_UNPACK_SOURCE;

static GLenum
Ps4FboGetUnpackSource(
    PPS4OGL_FBO_STATE State, GLenum Target, ULONG Width, ULONG Height, GLenum Format,
    GLenum Type, const GLvoid *Pixels, PS4OGL_UNPACK_SOURCE *Source)
{
    PS4OGL_VOLUME_PIXELS Layout;
    size_t Offset, End;
    ULONG Bpp = Ps4FboBytesPerPixel(Format, Type);
    ULONG Unit = Ps4FboBytesPerPixel(GL_RED, Type);
    BOOL UsePbo = State->Host.IsPboBound && State->Host.IsPboBound(State->Host.Context, TRUE);

    Source->Data = NULL;
    if (!UsePbo && Pixels == NULL)
        return GL_NO_ERROR;
    if (!Ps4FboVolumePixelLayout(State, TRUE, Target, Width, Height, 1u, Bpp, &Layout) ||
        FAILED(SizeTAdd((SIZE_T)(UINT_PTR)Pixels, Layout.Skip, &Offset)) ||
        FAILED(SizeTAdd(Offset, Layout.Span, &End)) ||
        FAILED(SizeTMult(Width, Bpp, &Source->RowBytes)))
        return GL_INVALID_OPERATION;

    if (UsePbo)
    {
        if (!State->Host.GetPboPtr || (UINT_PTR)Pixels % Unit != 0u ||
            !(Source->Data = State->Host.GetPboPtr(State->Host.Context, TRUE, Offset, Layout.Span)))
            return GL_INVALID_OPERATION;
    }
    else
    {
        Source->Data = (const UCHAR *)(UINT_PTR)Offset;
    }
    Source->RowStride = Layout.RowStride;
    Source->SwapUnit = State->UnpackSwapBytes ? Unit : 1u;
    return GL_NO_ERROR;
}

static VOID
Ps4FboUnpackImageRow(
    const PS4OGL_UNPACK_SOURCE *Source, ULONG Row, UCHAR *Scratch, ULONG *Dst,
    ULONG Width, GLenum Format, GLenum Type, BOOL ForceOpaque)
{
    const UCHAR *Data = Source->Data + (SIZE_T)Row * Source->RowStride;
    if (Scratch)
    {
        memcpy(Scratch, Data, Source->RowBytes);
        Ps4FboSwapPixelElements(Scratch, Source->RowBytes, Source->SwapUnit);
        Data = Scratch;
    }
    Ps4FboUnpackRowToBgra(Data, Dst, Width, Format, Type, ForceOpaque);
}

static GLfloat
Ps4FboScalarToFloat(ULONG Bits, GLenum Type)
{
    GLfloat Value;

    switch (Type)
    {
        /* Signed pixel transfers to non-SNORM images use the full signed range. */
        case GL_BYTE:           return (GLfloat)((2.0 * (GLbyte)Bits + 1.0) / 255.0);
        case GL_UNSIGNED_BYTE:  return (GLfloat)(Bits / 255.0);
        case GL_SHORT:          return (GLfloat)((2.0 * (GLshort)Bits + 1.0) / 65535.0);
        case GL_UNSIGNED_SHORT: return (GLfloat)(Bits / 65535.0);
        case GL_INT:            return (GLfloat)((2.0 * (GLint)Bits + 1.0) / 4294967295.0);
        case GL_UNSIGNED_INT:   return (GLfloat)(Bits / 4294967295.0);
        case GL_HALF_FLOAT:     return Ps4FboHalfToFloat((USHORT)Bits);
        default:                memcpy(&Value, &Bits, sizeof(Value)); return Value;
    }
}

static ULONG
Ps4FboFloatToScalar(GLfloat Value, GLenum Type)
{
    BOOL Signed = Type == GL_BYTE || Type == GL_SHORT || Type == GL_INT;
    double Max = Type == GL_BYTE || Type == GL_UNSIGNED_BYTE ? 255.0 :
                 Type == GL_SHORT || Type == GL_UNSIGNED_SHORT ? 65535.0 : 4294967295.0;
    double Low = Signed ? -1.0 : 0.0, Normalized;
    ULONG Bits;

    if (Type == GL_HALF_FLOAT)
        return Ps4FboFloatToHalf(Value);
    if (Type == GL_FLOAT)
    {
        memcpy(&Bits, &Value, sizeof(Bits));
        return Bits;
    }
    Normalized = Value > Low ? min((double)Value, 1.0) : Value <= Low ? Low : 0.0;
    /* Table 4.9: scale to the full range before the signed bias and truncation. */
    return Signed ? (ULONG)(LONGLONG)((Normalized * Max - 1.0) / 2.0) : (ULONG)(Normalized * Max + 0.5);
}

/* Convert one row of client pixels to or from RGBA float. FALSE means the format/type pair is
 * not supported; a zero Count only checks the pair. */
static BOOL
Ps4FboTransferFloatRow(GLfloat *Rgba, UCHAR *Client, ULONG Count, GLenum Format, GLenum Type, BOOL Unpack)
{
    static const UCHAR Channels[][5] = {
        {1, 0}, {1, 1}, {1, 2}, {1, 3}, {2, 0, 1}, {2, 0, 3},
        {3, 0, 1, 2}, {3, 2, 1, 0}, {4, 0, 1, 2, 3}, {4, 2, 1, 0, 3}
    };
    const UCHAR *Map;
    ULONG Unit = Ps4FboBytesPerPixel(GL_RED, Type), Bpp = Ps4FboBytesPerPixel(Format, Type), C;

    switch (Format)
    {
        case GL_LUMINANCE:
        case GL_RED:   Map = Channels[0]; break;
        case GL_GREEN: Map = Channels[1]; break;
        case GL_BLUE:  Map = Channels[2]; break;
        case GL_ALPHA: Map = Channels[3]; break;
        case GL_RG:    Map = Channels[4]; break;
        case GL_LUMINANCE_ALPHA: Map = Channels[5]; break;
        case GL_RGB:   Map = Channels[6]; break;
        case GL_BGR:   Map = Channels[7]; break;
        case GL_RGBA:  Map = Channels[8]; break;
        case GL_BGRA:  Map = Channels[9]; break;
        default: return FALSE;
    }

    switch (Type)
    {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE:
        case GL_SHORT:
        case GL_UNSIGNED_SHORT:
        case GL_INT:
        case GL_UNSIGNED_INT:
        case GL_HALF_FLOAT:
        case GL_FLOAT:
            for (; Count != 0u; --Count, Rgba += 4)
            {
                if (Unpack)
                {
                    Rgba[0] = Rgba[1] = Rgba[2] = 0.0f;
                    Rgba[3] = 1.0f;
                }
                for (C = 1u; C <= Map[0]; ++C, Client += Unit)
                {
                    ULONG Bits = 0u;
                    if (Unpack)
                    {
                        memcpy(&Bits, Client, Unit);
                        Rgba[Map[C]] = Ps4FboScalarToFloat(Bits, Type);
                    }
                    else
                    {
                        Bits = Ps4FboFloatToScalar(Rgba[Map[C]], Type);
                        memcpy(Client, &Bits, Unit);
                    }
                }
                if (Unpack && (Format == GL_LUMINANCE || Format == GL_LUMINANCE_ALPHA))
                    Rgba[1] = Rgba[2] = Rgba[0];
            }
            return TRUE;
        case GL_UNSIGNED_INT_10F_11F_11F_REV:
            if (Format != GL_RGB)
                return FALSE;
            for (; Count != 0u; --Count, Rgba += 4, Client += Bpp)
            {
                ULONG Packed;
                if (Unpack)
                {
                    memcpy(&Packed, Client, sizeof(Packed));
                    Ps4FboDecodeFloatRow(GL_R11F_G11F_B10F, &Packed, Rgba, 1u);
                }
                else
                {
                    Ps4FboEncodeFloatRow(GL_R11F_G11F_B10F, Rgba, &Packed, 1u);
                    memcpy(Client, &Packed, sizeof(Packed));
                }
            }
            return TRUE;
        case GL_UNSIGNED_BYTE_3_3_2:
        case GL_UNSIGNED_BYTE_2_3_3_REV:
        case GL_UNSIGNED_SHORT_5_6_5:
        case GL_UNSIGNED_SHORT_5_6_5_REV:
        case GL_UNSIGNED_SHORT_4_4_4_4:
        case GL_UNSIGNED_SHORT_4_4_4_4_REV:
        case GL_UNSIGNED_SHORT_5_5_5_1:
        case GL_UNSIGNED_SHORT_1_5_5_5_REV:
        case GL_UNSIGNED_INT_8_8_8_8:
        case GL_UNSIGNED_INT_8_8_8_8_REV:
            /* These normalized types have at most eight bits per channel. */
            for (; Count != 0u; --Count, Rgba += 4, Client += Bpp)
            {
                ULONG Pixel;
                if (Unpack)
                {
                    Ps4FboUnpackRowToBgra(Client, &Pixel, 1u, Format, Type, FALSE);
                    Rgba[0] = ((Pixel >> 16) & 0xFFu) / 255.0f;
                    Rgba[1] = ((Pixel >> 8) & 0xFFu) / 255.0f;
                    Rgba[2] = (Pixel & 0xFFu) / 255.0f;
                    Rgba[3] = (Pixel >> 24) / 255.0f;
                }
                else
                {
                    Pixel = ((ULONG)Ps4FboClampU8(Rgba[3]) << 24) | ((ULONG)Ps4FboClampU8(Rgba[0]) << 16) |
                            ((ULONG)Ps4FboClampU8(Rgba[1]) << 8) | Ps4FboClampU8(Rgba[2]);
                    Ps4FboPackRowFromBgra(&Pixel, Client, 1u, Format, Type);
                }
            }
            return TRUE;
        default:
            /* 10_10_10_2 and shared exponents would silently lose precision or range. */
            return FALSE;
    }
}

static GLenum
Ps4FboUploadFloatImage(
    PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE S, ULONG X, ULONG Y, ULONG W, ULONG H,
    GLenum Format, GLenum Type, const PS4OGL_UNPACK_SOURCE *Source)
{
    ULONG Words = Ps4FboTexelWords(S->InternalFormat), Row;
    SIZE_T RowWords = (SIZE_T)W * Words, LineBytes = (SIZE_T)W * 4u * sizeof(GLfloat);
    GLenum Error = GL_NO_ERROR;
    ULONG *Native;
    GLfloat *Line;
    UCHAR *Scratch;

    if (!Ps4FboTransferFloatRow(NULL, NULL, 0u, Format, Type, TRUE))
        return GL_INVALID_OPERATION;
    /* PS4OGL_FBO_MAX_DIM bounds the image to 1 GiB, so these sizes cannot overflow. */
    Native = HeapAlloc(GetProcessHeap(), 0, RowWords * H * sizeof(*Native) + LineBytes + Source->RowBytes);
    if (!Native)
        return GL_OUT_OF_MEMORY;
    Line = (GLfloat *)(Native + RowWords * H);
    Scratch = (UCHAR *)Line + LineBytes;
    for (Row = 0u; Row < H; ++Row)
    {
        memcpy(Scratch, Source->Data + (SIZE_T)Row * Source->RowStride, Source->RowBytes);
        if (Source->SwapUnit > 1u)
            Ps4FboSwapPixelElements(Scratch, Source->RowBytes, Source->SwapUnit);
        Ps4FboTransferFloatRow(Line, Scratch, W, Format, Type, TRUE);
        Ps4FboEncodeFloatRow(S->InternalFormat, Line, Native + Row * RowWords, W);
    }
    if (!Ps4FboWriteStorageRect(State, S, 0u, X, Y, W, H, Native, (ULONG)RowWords))
        Error = GL_INVALID_OPERATION;
    HeapFree(GetProcessHeap(), 0, Native);
    return Error;
}

static GLenum
Ps4FboReadFloatImage(
    PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE S, ULONG X, ULONG Y, ULONG W, ULONG H,
    GLenum Format, GLenum Type, UCHAR *Client, SIZE_T RowStride)
{
    ULONG Words = Ps4FboTexelWords(S->InternalFormat), Row;
    ULONG Unit = Ps4FboBytesPerPixel(GL_RED, Type);
    SIZE_T RowWords = (SIZE_T)W * Words;
    GLenum Error = GL_NO_ERROR;
    ULONG *Native;
    GLfloat *Line;

    if (!Ps4FboTransferFloatRow(NULL, NULL, 0u, Format, Type, FALSE))
        return GL_INVALID_OPERATION;
    Native = HeapAlloc(GetProcessHeap(), 0, RowWords * H * sizeof(*Native) + (SIZE_T)W * 4u * sizeof(*Line));
    if (!Native)
        return GL_OUT_OF_MEMORY;
    Line = (GLfloat *)(Native + RowWords * H);
    if (!Ps4FboReadStorageRect(State, S, 0u, X, Y, W, H, Native, (ULONG)RowWords))
        Error = GL_INVALID_OPERATION;
    for (Row = 0u; Row < H && Error == GL_NO_ERROR; ++Row, Client += RowStride)
    {
        Ps4FboDecodeFloatRow(S->InternalFormat, Native + Row * RowWords, Line, W);
        Ps4FboTransferFloatRow(Line, Client, W, Format, Type, FALSE);
        if (State->PackSwapBytes && Unit > 1u)
            Ps4FboSwapPixelElements(Client, (SIZE_T)W * Ps4FboBytesPerPixel(Format, Type), Unit);
    }
    HeapFree(GetProcessHeap(), 0, Native);
    return Error;
}

/* Copy texels between float images of the same layout; anything else needs a conversion. */
static BOOL
Ps4FboCopyFloatRect(
    PPS4OGL_FBO_STATE State, const PS4OGL_HW_SURFACE_DESC *Src, ULONG SrcX, ULONG SrcY,
    const PS4OGL_HW_SURFACE_DESC *Dst, ULONG DstX, ULONG DstY, ULONG W, ULONG H, PULONGLONG Fence)
{
    PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
    PS4GPU_ESCAPE_BLT_2D Blt;
    ULONG Words, Format = Ps4OglFboFloatFormat(Src->InternalFormat, &Words);

    if (!Kmt || Src->BoHandle == 0u || Dst->BoHandle == 0u || Src->BoHandle == Dst->BoHandle ||
        Format == PS4_3D_FMT_UNKNOWN || Format != Ps4OglFboFloatFormat(Dst->InternalFormat, NULL) ||
        (Ps4FboHasAlphaChannel(Src->InternalFormat) && !Ps4FboHasAlphaChannel(Dst->InternalFormat)))
        return FALSE;

    /* The DMA engine copies up to 32 bits per element, so address each texel as whole words. */
    ZeroMemory(&Blt, sizeof(Blt));
    Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
    Blt.DstBoHandle = Dst->BoHandle;
    Blt.SrcBoHandle = Src->BoHandle;
    Blt.DstPitchBytes = Dst->PitchPixels * Words * sizeof(ULONG);
    Blt.SrcPitchBytes = Src->PitchPixels * Words * sizeof(ULONG);
    Blt.DstX = DstX * Words;
    Blt.DstY = DstY;
    Blt.SrcX = SrcX * Words;
    Blt.SrcY = SrcY;
    Blt.Width = W * Words;
    Blt.Height = H;
    Blt.BytesPerPixel = sizeof(ULONG);
    if (Ps4FboBlt2d(State, Kmt, &Blt) != 0)
        return FALSE;
    *Fence = Blt.Fence;
    return TRUE;
}

static GLenum
Ps4FboUploadSubImage(
    PPS4OGL_FBO_STATE State,
    PPS4OGL_SURFACE_STORAGE S,
    ULONG XOffset,
    ULONG YOffset,
    ULONG Width,
    ULONG Height,
    GLenum Format,
    GLenum Type,
    const PS4OGL_UNPACK_SOURCE *Source)
{
    UCHAR *Scratch = NULL;
    BOOL ForceOpaque = !Ps4FboHasAlphaChannel(S->InternalFormat);
    GLenum Error = GL_NO_ERROR;
    ULONG Row;

    if (Ps4OglFboFloatFormat(S->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN)
        return Ps4FboUploadFloatImage(State, S, XOffset, YOffset, Width, Height, Format, Type, Source);
    if (Source->SwapUnit > 1u)
    {
        Scratch = HeapAlloc(GetProcessHeap(), 0, Source->RowBytes);
        if (!Scratch)
            return GL_OUT_OF_MEMORY;
    }
    if (S->PendingClear && (XOffset != 0 || YOffset != 0 || Width != S->Width || Height != S->Height))
        Ps4FboFlushPendingClear(State, S);

    /* Fast path 1: mapped GTT BO direct unpack without temporary image allocation */
    if (S->MappedVa != NULL)
    {
        ULONG *DstBase = (ULONG *)S->MappedVa;
        if (!Ps4FboWaitSurfaceFence(State, S))
        {
            Error = GL_INVALID_OPERATION;
            goto done;
        }
        for (Row = 0; Row < Height; Row++)
        {
            Ps4FboUnpackImageRow(Source, Row, Scratch,
                                DstBase + (SIZE_T)(YOffset + Row) * S->PitchPixels + XOffset,
                                Width, Format, Type, ForceOpaque);
        }
        goto done;
    }

    /* Fast path 2: VRAM BO direct unpack into mapped GTT staging ring slot + async sDMA0 COPY_2D
     * (KMD orders GFX7->sDMA0 on GPU via POLL_REG_MEM). */
    if (S->BoHandle != 0u)
    {
        PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
        ULONG StagingPitch = Ps4FboAlignPitch(Width);
        ULONGLONG StagingBytes = (ULONGLONG)StagingPitch * (ULONGLONG)Height * 4ULL;
        PPS4OGL_FBO_STAGING_SLOT StageSlot = Kmt ? Ps4FboAcquireStagingSlot(State, Kmt, StagingBytes) : NULL;
        if (StageSlot != NULL)
        {
            ULONG *StageDst = (ULONG *)StageSlot->Va;
            PS4GPU_ESCAPE_BLT_2D Blt;

            for (Row = 0; Row < Height; Row++)
                Ps4FboUnpackImageRow(Source, Row, Scratch, StageDst + (SIZE_T)Row * StagingPitch,
                                    Width, Format, Type, ForceOpaque);

            ZeroMemory(&Blt, sizeof(Blt));
            Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
            Blt.DstBoHandle = S->BoHandle;
            Blt.SrcBoHandle = StageSlot->Bo.Handle;
            Blt.DstPitchBytes = S->PitchPixels * 4u;
            Blt.SrcPitchBytes = StagingPitch * 4u;
            Blt.DstX = XOffset;
            Blt.DstY = YOffset;
            Blt.SrcX = 0u;
            Blt.SrcY = 0u;
            Blt.Width = Width;
            Blt.Height = Height;
            Blt.BytesPerPixel = 4u;
            Blt.WaitIdle = 0u;
            if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
            {
                S->LastFence = Blt.Fence;
                S->LastFenceRing = PS4GPU_RING_SDMA0;
                StageSlot->LastFence = Blt.Fence;
                StageSlot->LastFenceRing = PS4GPU_RING_SDMA0;
                goto done;
            }
        }
    }

    /* Fallback: convert to scratch buffer + Ps4KmtBoWrite / CpuFallback */
    {
        ULONG *TmpBgra;
        size_t NativeBytes;
        if (FAILED(SizeTMult(Width, sizeof(*TmpBgra), &NativeBytes)) ||
            FAILED(SizeTMult(NativeBytes, Height, &NativeBytes)) ||
            !(TmpBgra = HeapAlloc(GetProcessHeap(), 0, NativeBytes)))
        {
            Error = GL_OUT_OF_MEMORY;
            goto done;
        }
        for (Row = 0; Row < Height; Row++)
            Ps4FboUnpackImageRow(Source, Row, Scratch, TmpBgra + (SIZE_T)Row * Width,
                                Width, Format, Type, ForceOpaque);
        if (!Ps4FboWriteStorageRect(State, S, 0u, XOffset, YOffset, Width, Height, TmpBgra, Width))
            Error = GL_INVALID_OPERATION;
        HeapFree(GetProcessHeap(), 0, TmpBgra);
    }

done:
    if (Error == GL_NO_ERROR)
    {
        S->PendingClear = FALSE;
        S->InMipSnapshot = FALSE;
    }
    if (Scratch)
        HeapFree(GetProcessHeap(), 0, Scratch);
    return Error;
}

static PPS4OGL_TEXTURE_OBJ
Ps4FboGetBoundTexForTarget(PPS4OGL_FBO_STATE State, GLenum Target)
{
    return State->TextureUnits[State->ActiveTexUnit][Ps4FboTextureBinding(Target)];
}

static GLenum
Ps4FboVolumePixelType(GLenum Format, GLenum Type, ULONG *Bpp, ULONG *Unit)
{
    switch (Format)
    {
        case GL_RED:
        case GL_RG:
        case GL_RGB:
        case GL_BGR:
        case GL_RGBA:
        case GL_BGRA:
            break;
        default:
            return GL_INVALID_ENUM;
    }

    switch (Type)
    {
        case GL_UNSIGNED_BYTE:
            *Unit = 1u;
            break;
        case GL_HALF_FLOAT:
            *Unit = 2u;
            break;
        case GL_UNSIGNED_INT_8_8_8_8:
        case GL_UNSIGNED_INT_8_8_8_8_REV:
            if (Format != GL_RGBA && Format != GL_BGRA)
                return GL_INVALID_OPERATION;
            /* Fall through */
        case GL_FLOAT:
            *Unit = 4u;
            break;
        default:
            return GL_INVALID_ENUM;
    }
    *Bpp = Ps4FboBytesPerPixel(Format, Type);
    return GL_NO_ERROR;
}

static GLenum
Ps4FboMipPixelType(GLenum InternalFormat, GLenum Format, GLenum Type, ULONG *Bpp, ULONG *Unit)
{
    GLenum Error;

    if (InternalFormat != GL_DEPTH_COMPONENT32F)
        return Ps4FboVolumePixelType(Format, Type, Bpp, Unit);
    if (Format != GL_DEPTH_COMPONENT)
        return GL_INVALID_OPERATION;
    Error = Ps4OglDepthStencilScalarType(Type, Unit);
    if (Error == GL_NO_ERROR)
        *Bpp = *Unit;
    return Error;
}

static GLfloat
Ps4FboUnpackDepthSample(const UCHAR *Data, GLenum Type, ULONG Unit, BOOL Swap)
{
    ULONG Bits = 0u;
    GLfloat Value;

    memcpy(&Bits, Data, Unit);
    if (Swap)
        Ps4FboSwapPixelElements((UCHAR *)&Bits, Unit, Unit);
    switch (Type)
    {
        /* Signed pixel transfers to non-SNORM images use the full signed range. */
        case GL_BYTE:           Value = (GLfloat)((2.0 * (GLbyte)Bits + 1.0) / 255.0); break;
        case GL_UNSIGNED_BYTE:  Value = (GLfloat)(Bits / 255.0); break;
        case GL_SHORT:          Value = (GLfloat)((2.0 * (GLshort)Bits + 1.0) / 65535.0); break;
        case GL_UNSIGNED_SHORT: Value = (GLfloat)(Bits / 65535.0); break;
        case GL_INT:            Value = (GLfloat)((2.0 * (GLint)Bits + 1.0) / 4294967295.0); break;
        case GL_UNSIGNED_INT:   Value = (GLfloat)(Bits / 4294967295.0); break;
        case GL_HALF_FLOAT:     Value = Ps4FboHalfToFloat((USHORT)Bits); break;
        default:               memcpy(&Value, &Bits, sizeof(Value)); break;
    }
    return Value > 0.0f ? min(Value, 1.0f) : 0.0f;
}

static GLenum
Ps4FboTransferDepthTiles(
    PPS4OGL_SURFACE_STORAGE S, PPS4KMT_DEVICE Kmt, UCHAR *Base, BOOL Unpack, BOOL Swap,
    ULONG X, ULONG Y, ULONG W, ULONG H, GLenum Type, ULONG Unit, UCHAR *Client, SIZE_T RowStride)
{
    ULONG FirstX = X & ~7u, EndX = X + W, EndY = Y + H;
    ULONG Span = (((EndX + 7u) & ~7u) - FirstX) * 8u * sizeof(GLfloat);
    BOOL PartialX = X != FirstX || (EndX & 7u) != 0u;
    GLfloat *Scratch = NULL;
    GLenum Error = GL_NO_ERROR;
    ULONG TileX, TileY;

    if (!Base)
    {
        Scratch = HeapAlloc(GetProcessHeap(), 0, Span);
        if (!Scratch)
            return GL_OUT_OF_MEMORY;
    }

    for (TileY = Y & ~7u; TileY < EndY; TileY += 8u)
    {
        ULONG Y0 = max(Y, TileY), Y1 = min(EndY, TileY + 8u);
        ULONGLONG Offset = ((ULONGLONG)TileY * S->PitchPixels + FirstX * 8u) * sizeof(GLfloat);
        GLfloat *Tiles = Base ? (GLfloat *)(Base + (SIZE_T)Offset) : Scratch;

        if (Scratch && (!Unpack || PartialX || Y1 - Y0 != 8u) &&
            Ps4KmtBoRead(Kmt, S->BoHandle, Offset, Scratch, Span) != 0)
        {
            Error = GL_INVALID_OPERATION;
            break;
        }
        for (TileX = FirstX; TileX < EndX; TileX += 8u)
        {
            GLfloat *Tile = Tiles + (TileX - FirstX) * 8u;
            ULONG X0 = max(X, TileX), X1 = min(EndX, TileX + 8u);
            ULONG Row, Col;
            for (Row = Y0; Row < Y1; ++Row)
            {
                for (Col = X0; Col < X1; ++Col)
                {
                    UCHAR *Data = Client + (SIZE_T)(Row - Y) * RowStride + (SIZE_T)(Col - X) * Unit;
                    ULONG Index = Ps4OglFboDepthMicrotileIndex(Col, Row);
                    if (Unpack)
                        Tile[Index] = Ps4FboUnpackDepthSample(Data, Type, Unit, Swap);
                    else
                        Ps4OglPackDepthStencilSample(Data, Unit, GL_DEPTH_COMPONENT, Type, Swap, Tile[Index], 0);
                }
            }
        }
        if (Scratch && Unpack && Ps4KmtBoWrite(Kmt, S->BoHandle, Offset, Scratch, Span) != 0)
        {
            Error = GL_INVALID_OPERATION;
            break;
        }
    }
    if (Scratch)
        HeapFree(GetProcessHeap(), 0, Scratch);
    return Error;
}

static GLenum
Ps4FboTransferMip(
    PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE S, BOOL Unpack, GLenum Target,
    ULONG X, ULONG Y, ULONG Z, ULONG W, ULONG H, ULONG D,
    GLenum Format, GLenum Type, const GLvoid *Pixels)
{
    PS4OGL_VOLUME_PIXELS Layout;
    ULONG Bpp, Unit, Slice, Row, ReadMask = ~0u, ReadFill = 0u;
    size_t Offset, End, RowBytes, NativeRowBytes;
    UCHAR *Client, *Scratch, *Base;
    ULONG *Native;
    PPS4KMT_DEVICE Kmt = NULL;
    GLenum Error = Ps4FboMipPixelType(S->InternalFormat, Format, Type, &Bpp, &Unit);
    BOOL UsePbo = State->Host.IsPboBound(State->Host.Context, Unpack);
    BOOL Swap = Unpack ? State->UnpackSwapBytes : State->PackSwapBytes;

    if (Error != GL_NO_ERROR)
        return Error;
    /* Float images exist only as single-level storage outside this path. */
    if (Ps4OglFboFloatFormat(S->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN)
        return GL_INVALID_OPERATION;
    if (W == 0 || H == 0 || D == 0)
        return GL_NO_ERROR;
    if (!Ps4FboVolumePixelLayout(State, Unpack, Target, W, H, D, Bpp, &Layout) ||
        FAILED(SizeTAdd((SIZE_T)(UINT_PTR)Pixels, Layout.Skip, &Offset)) ||
        FAILED(SizeTAdd(Offset, Layout.Span, &End)))
        return GL_INVALID_OPERATION;

    if (UsePbo)
    {
        if ((UINT_PTR)Pixels % Unit != 0u)
            return GL_INVALID_OPERATION;
        Client = State->Host.GetPboPtr(State->Host.Context, Unpack, Offset, Layout.Span);
        if (Client == NULL)
            return GL_INVALID_OPERATION;
    }
    else
    {
        if (Pixels == NULL)
            return GL_INVALID_OPERATION;
        Client = (UCHAR *)(UINT_PTR)Offset;
    }

    Ps4FboFlushPendingClear(State, S);
    if (!Ps4FboWaitSurfaceFence(State, S))
        return GL_INVALID_OPERATION;

    Base = S->MappedVa != NULL ? S->MappedVa : (UCHAR *)S->CpuFallback;
    if (Base == NULL)
    {
        Kmt = Ps4FboGetKmt(State);
        if (Kmt == NULL || S->BoHandle == 0u)
            return GL_INVALID_OPERATION;
    }
    if (S->InternalFormat == GL_DEPTH_COMPONENT32F)
        return Ps4FboTransferDepthTiles(S, Kmt, Base, Unpack, Swap, X, Y, W, H, Type, Unit, Client, Layout.RowStride);
    if (!Unpack && State->CoreProfile)
        Ps4FboGetColorReadMask(S->InternalFormat, &ReadMask, &ReadFill);
    RowBytes = (SIZE_T)W * Bpp;
    NativeRowBytes = (SIZE_T)W * sizeof(*Native);
    Native = HeapAlloc(GetProcessHeap(), 0, NativeRowBytes + RowBytes);
    if (Native == NULL)
        return GL_OUT_OF_MEMORY;
    if (Unpack)
        S->InMipSnapshot = FALSE;
    Scratch = (UCHAR *)Native + NativeRowBytes;
    for (Slice = 0; Slice < D; ++Slice)
    {
        for (Row = 0; Row < H; ++Row)
        {
            ULONGLONG Storage = (((ULONGLONG)(Z + Slice) * S->Height + Y + Row) * S->PitchPixels + X) * sizeof(*Native);
            UCHAR *Data = Client + (SIZE_T)Slice * Layout.SliceStride + (SIZE_T)Row * Layout.RowStride;
            LONG Status = 0;

            if (Unpack)
            {
                memcpy(Scratch, Data, RowBytes);
                if (Swap && Unit > 1u)
                    Ps4FboSwapPixelElements(Scratch, RowBytes, Unit);
                Ps4FboUnpackRowToBgra(Scratch, Native, W, Format, Type, !Ps4FboHasAlphaChannel(S->InternalFormat));
                if (Base != NULL)
                    memcpy(Base + (SIZE_T)Storage, Native, NativeRowBytes);
                else
                    Status = Ps4KmtBoWrite(Kmt, S->BoHandle, Storage, Native, (ULONG)NativeRowBytes);
            }
            else
            {
                if (Base != NULL)
                    memcpy(Native, Base + (SIZE_T)Storage, NativeRowBytes);
                else
                    Status = Ps4KmtBoRead(Kmt, S->BoHandle, Storage, Native, (ULONG)NativeRowBytes);
                if (Status == 0)
                {
                    if (ReadMask != ~0u)
                        Ps4FboMaskColorRow(Native, Native, W, ReadMask, ReadFill);
                    Ps4FboPackRowFromBgra(Native, Scratch, W, Format, Type);
                    if (Swap && Unit > 1u)
                        Ps4FboSwapPixelElements(Scratch, RowBytes, Unit);
                    memcpy(Data, Scratch, RowBytes);
                }
            }
            if (Status != 0)
            {
                HeapFree(GetProcessHeap(), 0, Native);
                return GL_INVALID_OPERATION;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Native);
    return GL_NO_ERROR;
}

static GLenum
Ps4FboCopyImageSub(
    PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE Dst,
    ULONG DstX, ULONG DstY, ULONG DstZ, GLint X, GLint Y, ULONG W, ULONG H);

static BOOL
Ps4FboIsRgbMipFormat(GLenum Format)
{
    return Format == GL_RGB || Format == GL_RGB8 || Format == GL_RGBA || Format == GL_RGBA8;
}

static GLenum
Ps4FboPackMip2d(PPS4OGL_FBO_STATE State, PPS4OGL_TEXTURE_OBJ Tex,
               const PS4_GFX7_MIP2D_LEVEL *Layout, ULONG Levels, ULONG Span)
{
    const ULONG BlockRows = 32u;
    PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
    PS4OGL_MIP_SNAPSHOT *Snapshot = Tex->MipSnapshot;
    PPS4OGL_SURFACE_STORAGE Packed;
    ULONG Level;
    UCHAR *Scratch = NULL;
    GLenum Error = GL_NO_ERROR;

    if (!Kmt)
        return GL_INVALID_OPERATION;
    if (!Snapshot)
    {
        Snapshot = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Snapshot));
        if (!Snapshot)
            return GL_OUT_OF_MEMORY;
        Tex->MipSnapshot = Snapshot;
    }

    Packed = &Snapshot->Storage;
    if (!Ps4FboWaitSurfaceFence(State, Packed))
        return GL_INVALID_OPERATION;
    Snapshot->Levels = 0u;
    if (Packed->BoBytes < Span)
    {
        PS4KMT_BO Bo;
        ULONG Flags = PS4GPU_BO_FLAG_CPU_ACCESS | PS4GPU_BO_FLAG_ZERO_INIT;
        Ps4FboFreeStorage(State, Packed);
        if (Ps4KmtBoCreate(Kmt, Span, 4096ULL, PS4GPU_BO_DOMAIN_GTT, Flags, &Bo) != 0 &&
            Ps4KmtBoCreate(Kmt, Span, 4096ULL, PS4GPU_BO_DOMAIN_VRAM, Flags, &Bo) != 0)
            return GL_OUT_OF_MEMORY;
        if (Bo.Handle == 0u || Bo.ActualSize < Span)
        {
            if (Bo.Handle != 0u)
                Ps4KmtBoDestroy(Kmt, Bo.Handle);
            return GL_OUT_OF_MEMORY;
        }
        Packed->BoHandle = Bo.Handle;
        Packed->BoDomain = Bo.Domain;
        Packed->BoBytes = Bo.ActualSize;
        if (Bo.Domain == PS4GPU_BO_DOMAIN_GTT)
        {
            PVOID Va = NULL;
            ULONGLONG Size = 0ULL;
            if (Ps4KmtBoMap(Kmt, Bo.Handle, &Va, &Size) == 0)
            {
                if (Va && Size >= Bo.ActualSize)
                    Packed->MappedVa = Va;
                else
                    Ps4KmtBoUnmap(Kmt, Bo.Handle);
            }
        }
    }
    if (!Packed->MappedVa)
    {
        Scratch = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)BlockRows * Layout[0].PitchBytes);
        if (!Scratch)
            return GL_OUT_OF_MEMORY;
    }

    for (Level = 0u; Level < Levels; ++Level)
    {
        PPS4OGL_SURFACE_STORAGE Image = Ps4FboMipStorage(Tex, Tex->BaseLevel + Level);
        ULONG Pitch = Layout[Level].PitchBytes, Y;
        for (Y = 0u; Y < Image->Height; Y += BlockRows)
        {
            ULONG Rows = min(BlockRows, Image->Height - Y);
            ULONG Offset = Layout[Level].Offset + Y * Pitch;
            UCHAR *Pixels = Packed->MappedVa ? (UCHAR *)Packed->MappedVa + Offset : Scratch;
            if (Scratch)
                ZeroMemory(Scratch, (SIZE_T)Rows * Pitch);
            if (!Ps4FboReadStorageRect(State, Image, 0u, 0u, Y, Image->Width, Rows,
                                      (ULONG *)Pixels, Pitch / sizeof(ULONG)) ||
                (Scratch && Ps4KmtBoWrite(Kmt, Packed->BoHandle, Offset, Scratch, Rows * Pitch) != 0))
            {
                Error = GL_INVALID_OPERATION;
                break;
            }
        }
        if (Error != GL_NO_ERROR)
            break;
        Image->InMipSnapshot = TRUE;
    }
    if (Scratch)
        HeapFree(GetProcessHeap(), 0, Scratch);
    if (Error == GL_NO_ERROR)
    {
        Snapshot->BaseLevel = Tex->BaseLevel;
        Snapshot->Levels = Levels;
    }
    return Error;
}

static GLenum
Ps4FboUseIncompleteFlatTexture(PPS4OGL_FBO_STATE State, PS4_3D_SRV_BINDING *Srv, PULONG BoHandle)
{
    PPS4OGL_SURFACE_STORAGE Black = &State->Share->IncompleteMip;
    ULONG Slices = PS4_3D_SRV_FLAG_GET_DIM(Srv->Flags) == PS4_3D_SRV_DIM_CUBE ? PS4OGL_CUBE_FACES : 1u;

    if (Black->BoHandle == 0u &&
        (!Ps4FboAllocStorage(State, Black, 1u, 1u, PS4OGL_CUBE_FACES, GL_RGB8, TRUE) || Black->BoHandle == 0u))
    {
        Ps4FboFreeStorage(State, Black);
        return GL_OUT_OF_MEMORY;
    }

    *BoHandle = Black->BoHandle;
    Srv->Format = PS4_3D_FMT_B8G8R8X8_UNORM;
    Srv->Width = Srv->Height = 1u;
    Srv->PitchBytes = Black->PitchPixels * sizeof(ULONG);
    Srv->ByteSize = Srv->PitchBytes * Slices;
    Srv->Flags &= PS4_3D_SRV_FLAG_DIM_MASK;
    Srv->DepthOrArray = Slices;
    Srv->MipLevels = 1u;
    return GL_NO_ERROR;
}

static GLenum
Ps4FboResolveCubeTextureLocked(
    PPS4OGL_FBO_STATE State, ULONG TextureUnit, GLenum MinFilter, PS4_3D_SRV_BINDING *Srv, PULONG BoHandle)
{
    PPS4OGL_TEXTURE_OBJ Tex = Ps4FboFindUnitTexture(State, TextureUnit, GL_TEXTURE_CUBE_MAP);
    PPS4OGL_SURFACE_STORAGE Faces[PS4OGL_CUBE_FACES], Images[PS4OGL_CUBE_FACES], Packed;
    PS4OGL_MIP_SNAPSHOT *Snapshot;
    ULONG Size, Face;
    GLenum Format;
    BOOL Current;

    if (!Tex || !Ps4FboGetCubeLevel(Tex, Tex->BaseLevel, Faces))
        return Ps4FboUseIncompleteFlatTexture(State, Srv, BoHandle);
    Size = Faces[0]->Width;
    Format = Faces[0]->InternalFormat;
    if (!Ps4FboIsRgbMipFormat(Format))
        return GL_INVALID_OPERATION;
    if (MinFilter != GL_NEAREST && MinFilter != GL_LINEAR)
    {
        ULONG W = Size;
        GLint Level;
        if (Tex->BaseLevel > Tex->MaxLevel)
            return Ps4FboUseIncompleteFlatTexture(State, Srv, BoHandle);
        for (Level = Tex->BaseLevel + 1; W > 1u && Level <= Tex->MaxLevel; ++Level)
        {
            W >>= 1;
            if (!Ps4FboGetCubeLevel(Tex, Level, Images) || Images[0]->Width != W ||
                Images[0]->InternalFormat != Format)
                return Ps4FboUseIncompleteFlatTexture(State, Srv, BoHandle);
        }
    }

    Snapshot = Tex->MipSnapshot;
    Current = Snapshot && Snapshot->Levels == 1u && Snapshot->BaseLevel == Tex->BaseLevel;
    for (Face = 0u; Face < PS4OGL_CUBE_FACES; ++Face)
        Current = Current && Faces[Face]->InMipSnapshot;
    if (!Current)
    {
        PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
        if (!Kmt)
            return GL_INVALID_OPERATION;
        if (!Snapshot)
        {
            Snapshot = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Snapshot));
            if (!Snapshot)
                return GL_OUT_OF_MEMORY;
            Tex->MipSnapshot = Snapshot;
        }
        Packed = &Snapshot->Storage;
        if (!Ps4FboWaitSurfaceFence(State, Packed))
            return GL_INVALID_OPERATION;
        Snapshot->Levels = 0u;
        if (!Ps4FboAllocStorage(State, Packed, Size, Size, PS4OGL_CUBE_FACES, Format, TRUE) ||
            Packed->BoHandle == 0u)
            return GL_OUT_OF_MEMORY;
        for (Face = 0u; Face < PS4OGL_CUBE_FACES; ++Face)
        {
            PPS4OGL_SURFACE_STORAGE Image = Faces[Face];
            PS4GPU_ESCAPE_BLT_2D Blt;
            Ps4FboFlushPendingClear(State, Image);
            if (Image->BoHandle == 0u)
                return GL_OUT_OF_MEMORY;
            ZeroMemory(&Blt, sizeof(Blt));
            Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
            Blt.SrcBoHandle = Image->BoHandle;
            Blt.DstBoHandle = Packed->BoHandle;
            Blt.SrcPitchBytes = Image->PitchPixels * sizeof(ULONG);
            Blt.DstPitchBytes = Packed->PitchPixels * sizeof(ULONG);
            Blt.DstY = Face * Size;
            Blt.Width = Blt.Height = Size;
            Blt.BytesPerPixel = sizeof(ULONG);
            if (Ps4FboBlt2d(State, Kmt, &Blt) != 0)
                return GL_INVALID_OPERATION;
            Image->LastFence = Packed->LastFence = Blt.Fence;
            Image->LastFenceRing = Packed->LastFenceRing = PS4GPU_RING_SDMA0;
        }
        for (Face = 0u; Face < PS4OGL_CUBE_FACES; ++Face)
            Faces[Face]->InMipSnapshot = TRUE;
        Snapshot->Levels = 1u;
        Snapshot->BaseLevel = Tex->BaseLevel;
    }

    Packed = &Snapshot->Storage;
    *BoHandle = Packed->BoHandle;
    Srv->Format = Ps4FboHasAlphaChannel(Format) ? PS4_3D_FMT_B8G8R8A8_UNORM : PS4_3D_FMT_B8G8R8X8_UNORM;
    Srv->Width = Srv->Height = Size;
    Srv->PitchBytes = Packed->PitchPixels * sizeof(ULONG);
    Srv->ByteSize = Srv->PitchBytes * Size * PS4OGL_CUBE_FACES;
    Srv->DepthOrArray = PS4OGL_CUBE_FACES;
    return GL_NO_ERROR;
}

static BOOL
Ps4FboRectangleParamValid(GLenum Pname, GLint Param)
{
    switch (Pname)
    {
        case GL_TEXTURE_MIN_FILTER:
            return Param == GL_NEAREST || Param == GL_LINEAR;
        case GL_TEXTURE_WRAP_S:
        case GL_TEXTURE_WRAP_T:
        case GL_TEXTURE_WRAP_R:
            return Param == GL_CLAMP_TO_EDGE || Param == GL_CLAMP_TO_BORDER;
        case GL_TEXTURE_BASE_LEVEL:
            return Param == 0;
        default:
            return TRUE;
    }
}

static GLenum
Ps4FboResolveFlatMipLocked(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _In_ GLenum Target,
    _In_ GLenum MinFilter,
    _In_ BOOL NativeMip2d,
    _Inout_ PS4_3D_SRV_BINDING *Srv,
    _Inout_ PULONG BoHandle)
{
    PPS4OGL_TEXTURE_OBJ Tex;
    PPS4OGL_SURFACE_STORAGE Base;
    PS4_GFX7_MIP2D_LEVEL Layout[PS4_GFX7_MIP2D_MAX_LEVELS];
    ULONG Levels = 1u, W, H, Span;
    BOOL Current, Srgb;
    GLenum Error;

    Tex = Ps4FboFindUnitTexture(State, TextureUnit, Target);
    Base = Ps4FboTextureBaseStorage(State, Tex);
    if (!Base || Base->Width == 0u || Base->Height == 0u ||
        (Target == GL_TEXTURE_1D_ARRAY && Base->Depth == 0u))
        return Ps4FboUseIncompleteFlatTexture(State, Srv, BoHandle);
    Srgb = Target == GL_TEXTURE_2D && Ps4OglFboIsSrgbFormat(Base->InternalFormat);
    if (!Srgb && !Ps4FboIsRgbMipFormat(Base->InternalFormat) && Base->InternalFormat != GL_DEPTH_COMPONENT32F)
        return GL_NO_ERROR;
    if (MinFilter == GL_NEAREST || MinFilter == GL_LINEAR)
        return *BoHandle != 0u ? GL_NO_ERROR : GL_OUT_OF_MEMORY;
    if (Tex->BaseLevel > Tex->MaxLevel)
        return Ps4FboUseIncompleteFlatTexture(State, Srv, BoHandle);

    W = Base->Width;
    H = Base->Height;
    Current = Base->InMipSnapshot;
    while ((W > 1u || H > 1u) && Tex->BaseLevel + (GLint)Levels <= Tex->MaxLevel)
    {
        PPS4OGL_SURFACE_STORAGE Image = Ps4FboMipStorage(Tex, Tex->BaseLevel + Levels);

        W = max(1u, W >> 1);
        H = max(1u, H >> 1);
        if (!Image || Image->Width != W || Image->Height != H ||
            (Target == GL_TEXTURE_1D_ARRAY && Image->Depth != Base->Depth) ||
            Image->InternalFormat != Base->InternalFormat)
            return Ps4FboUseIncompleteFlatTexture(State, Srv, BoHandle);
        Current = Current && Image->InMipSnapshot;
        ++Levels;
    }

    if (!NativeMip2d || Target != GL_TEXTURE_2D || Levels == 1u ||
        Srgb || Base->InternalFormat == GL_DEPTH_COMPONENT32F)
        return *BoHandle != 0u ? GL_NO_ERROR : GL_OUT_OF_MEMORY;
    if (!Ps4Gfx7Mip2dLayout(Base->Width, Base->Height, Levels, Layout, &Span))
        return GL_INVALID_OPERATION;
    if (!Current || !Tex->MipSnapshot || Tex->MipSnapshot->BaseLevel != Tex->BaseLevel ||
        Tex->MipSnapshot->Levels != Levels)
    {
        Error = Ps4FboPackMip2d(State, Tex, Layout, Levels, Span);
        if (Error != GL_NO_ERROR)
            return Error;
    }

    *BoHandle = Tex->MipSnapshot->Storage.BoHandle;
    Srv->Format = Ps4FboHasAlphaChannel(Base->InternalFormat)
        ? PS4_3D_FMT_B8G8R8A8_UNORM : PS4_3D_FMT_B8G8R8X8_UNORM;
    Srv->Width = Base->Width;
    Srv->Height = Base->Height;
    Srv->Flags = PS4GPU_SRV_NATIVE_MIP2D;
    Srv->MipLevels = Levels;
    Srv->PitchBytes = Layout[0].PitchBytes;
    Srv->ByteSize = Span;
    return GL_NO_ERROR;
}

GLenum
Ps4OglFboResolveFlatTexture(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _In_ GLenum Target,
    _In_ const PS4OGL_HW_SAMPLER_DESC *Sampler,
    _In_ BOOL NativeMip2d,
    _Inout_ PS4_3D_SRV_BINDING *Srv,
    _Inout_ PULONG BoHandle,
    _Out_ PBOOL Incomplete)
{
    GLenum Error;

    EnterCriticalSection(&State->Share->ObjectsLock);
    if (Target == GL_TEXTURE_RECTANGLE)
    {
        PPS4OGL_TEXTURE_OBJ Tex = Ps4FboFindUnitTexture(State, TextureUnit, Target);
        if (!Tex || Tex->Level0.Width == 0u || Tex->Level0.Height == 0u ||
            !Ps4FboRectangleParamValid(GL_TEXTURE_MIN_FILTER, Sampler->MinFilter) ||
            !Ps4FboRectangleParamValid(GL_TEXTURE_WRAP_S, Sampler->WrapS) ||
            !Ps4FboRectangleParamValid(GL_TEXTURE_WRAP_T, Sampler->WrapT) ||
            !Ps4FboRectangleParamValid(GL_TEXTURE_WRAP_R, Sampler->WrapR))
            Error = Ps4FboUseIncompleteFlatTexture(State, Srv, BoHandle);
        else
            Error = *BoHandle != 0u ? GL_NO_ERROR : GL_OUT_OF_MEMORY;
    }
    else if (Target == GL_TEXTURE_CUBE_MAP)
        Error = Ps4FboResolveCubeTextureLocked(State, TextureUnit, Sampler->MinFilter, Srv, BoHandle);
    else
        Error = Ps4FboResolveFlatMipLocked(State, TextureUnit, Target, Sampler->MinFilter, NativeMip2d, Srv, BoHandle);
    *Incomplete = *BoHandle != 0u && *BoHandle == State->Share->IncompleteMip.BoHandle;
    LeaveCriticalSection(&State->Share->ObjectsLock);
    return Error;
}

static GLenum
Ps4FboDefineFlatMip(
    PPS4OGL_FBO_STATE State, GLenum Target, GLint Level, GLenum InternalFormat,
    GLsizei Width, GLsizei Height, GLint Border, GLenum Format, GLenum Type,
    const GLvoid *Pixels, const POINT *CopySource)
{
    ULONG Limit = Ps4FboMipLevelLimit(Target, Level), Bpp, Unit;
    BOOL Array = Target == GL_TEXTURE_1D_ARRAY;
    ULONG Rows = Array ? 1u : (ULONG)Height;
    ULONG Layers = Array ? (ULONG)Height : 1u;
    BOOL Core2d = State->CoreProfile && Target == GL_TEXTURE_2D;
    BOOL Depth = Core2d && InternalFormat == GL_DEPTH_COMPONENT32F;
    BOOL FrontCopy = Core2d && Level == 0 && CopySource && Ps4FboReadsFrontColor(State) &&
                     Ps4FboIsSupportedColorFboFormat(InternalFormat);
    PS4OGL_SURFACE_STORAGE NewStorage = {0};
    PPS4OGL_SURFACE_STORAGE S;
    PPS4OGL_TEXTURE_OBJ Tex;
    GLenum Error;

    if (Limit == 0u || (ULONG)Width > Limit ||
        (ULONG)Height > (Array ? PS4OGL_FBO_MAX_VOLUME_DIM : Limit) ||
        (Ps4FboIsCubeFace(Target) && Width != Height) ||
        Border != 0 || (!Depth && !FrontCopy && !Ps4FboIsRgbMipFormat(InternalFormat) &&
                        !(Core2d && Ps4OglFboIsSrgbFormat(InternalFormat))))
        return GL_INVALID_VALUE;
    Error = Ps4FboMipPixelType(InternalFormat, Format, Type, &Bpp, &Unit);
    if (Error != GL_NO_ERROR)
        return Error;
    Tex = Ps4FboGetBoundTexForTarget(State, Target);
    if (!Tex)
        return GL_INVALID_OPERATION;
    if (Tex->Immutable && !Tex->DefiningImmutable)
        return GL_INVALID_OPERATION;

    if (Width == 0 || Height == 0)
    {
        NewStorage.Width = Width;
        NewStorage.Height = Rows;
        NewStorage.Depth = Layers;
        NewStorage.InternalFormat = InternalFormat;
    }
    else if (!Ps4FboAllocStorage(State, &NewStorage, Width, Rows, Layers, InternalFormat, TRUE) ||
             (Depth && NewStorage.BoHandle == 0u))
        Error = GL_OUT_OF_MEMORY;
    if (Error == GL_NO_ERROR && CopySource && (Depth || (Width != 0 && Height != 0)))
        Error = Ps4FboCopyImageSub(State, &NewStorage, 0u, 0u, 0u, CopySource->x, CopySource->y, Width, Height);
    else if (Error == GL_NO_ERROR && Width != 0 && Height != 0 &&
             (Pixels || State->Host.IsPboBound(State->Host.Context, TRUE)))
        Error = Ps4FboTransferMip(State, &NewStorage, TRUE, Target, 0u, 0u, 0u,
                                  Width, Rows, Layers, Format, Type, Pixels);

    if (Error == GL_NO_ERROR && Level != 0 && !Ps4FboEnsureMips(Tex))
        Error = GL_OUT_OF_MEMORY;
    if (Error == GL_NO_ERROR)
    {
        S = Ps4FboImageMipStorage(Tex, Target, Level, TRUE);
        if (S != NULL)
        {
            Ps4FboFreeStorage(State, S);
            *S = NewStorage;
        }
        else
            Error = GL_OUT_OF_MEMORY;
    }
    if (Error != GL_NO_ERROR)
        Ps4FboFreeStorage(State, &NewStorage);
    return Error;
}

static GLenum
Ps4FboFlatSubImageStorage(PPS4OGL_FBO_STATE State, GLenum Target, GLint Level,
                         GLint X, GLint Y, GLsizei Width, GLsizei Height,
                         PPS4OGL_SURFACE_STORAGE *Storage)
{
    PPS4OGL_SURFACE_STORAGE S =
        Ps4FboImageMipStorage(Ps4FboGetBoundTexForTarget(State, Target), Target, Level, FALSE);

    if (Ps4FboMipLevelLimit(Target, Level) == 0u || X < 0 || Y < 0 || Width < 0 || Height < 0)
        return GL_INVALID_VALUE;
    if (!S || S->InternalFormat == 0u)
        return GL_INVALID_OPERATION;
    if ((ULONG)X + (ULONG)Width > S->Width ||
        (ULONG)Y + (ULONG)Height > (Target == GL_TEXTURE_1D_ARRAY ? S->Depth : S->Height))
        return GL_INVALID_VALUE;
    *Storage = S;
    return GL_NO_ERROR;
}

static BOOL
Ps4FboIsCoreDepthLevel2d(PPS4OGL_FBO_STATE State, GLenum Target, GLint Level)
{
    if (State->CoreProfile && Target == GL_TEXTURE_2D)
    {
        PPS4OGL_SURFACE_STORAGE S = Ps4FboMipStorage(Ps4FboGetBoundTexForTarget(State, Target), Level);
        return S && S->InternalFormat == GL_DEPTH_COMPONENT32F;
    }
    return FALSE;
}

void APIENTRY
Ps4OglFbo_glTexImage2D(
    GLenum target, GLint level, GLint internalFormat,
    GLsizei width, GLsizei height, GLint border,
    GLenum format, GLenum type, const GLvoid *pixels)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    PPS4OGL_SURFACE_STORAGE S;
    PS4OGL_UNPACK_SOURCE Source = {0};
    GLenum Error;

    if (!State)
        return;
    if (target != GL_PROXY_TEXTURE_1D && target != GL_PROXY_TEXTURE_2D &&
        target != GL_PROXY_TEXTURE_CUBE_MAP && target != GL_PROXY_TEXTURE_1D_ARRAY &&
        target != GL_PROXY_TEXTURE_3D && target != GL_PROXY_TEXTURE_2D_ARRAY)
    {
        PPS4OGL_TEXTURE_OBJ ImmutableTex = Ps4FboGetBoundTexForTarget(State, target);
        if (ImmutableTex != NULL && ImmutableTex->Immutable && !ImmutableTex->DefiningImmutable)
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glTexImage2D");
            return;
        }
    }

    if (Ps4FboIsMultisampleTexture(target) || Ps4FboIsMultisampleProxy(target) ||
        (State->CoreProfile && (target == GL_TEXTURE_1D || target == GL_PROXY_TEXTURE_1D ||
                                target == GL_TEXTURE_CUBE_MAP)))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glTexImage2D");
        return;
    }
    if (target == GL_TEXTURE_1D_ARRAY || target == GL_PROXY_TEXTURE_1D_ARRAY ||
        (State->CoreProfile && (Ps4FboIsCubeFace(target) || target == GL_PROXY_TEXTURE_CUBE_MAP)))
    {
        GLenum Error;
        if (target == GL_PROXY_TEXTURE_1D_ARRAY || target == GL_PROXY_TEXTURE_CUBE_MAP)
        {
            ULONG Limit = Ps4FboMipLevelLimit(target, level), Bpp, Unit;
            BOOL Cube = target == GL_PROXY_TEXTURE_CUBE_MAP;
            Error = Ps4FboVolumePixelType(format, type, &Bpp, &Unit);
            if (Error == GL_NO_ERROR &&
                (Limit == 0u || width < 0 || height < 0 || (Cube && width != height) ||
                 border != 0 || !Ps4FboIsRgbMipFormat(internalFormat)))
                Error = GL_INVALID_VALUE;
            if (Error == GL_NO_ERROR)
            {
                BOOL Fits = (ULONG)width <= Limit && (ULONG)height <= (Cube ? Limit : PS4OGL_FBO_MAX_VOLUME_DIM);
                PS4OGL_PROXY_IMAGE *P = Cube ? &State->ProxyCube[level] : &State->Proxy1DArray[level];
                P->Width = Fits ? (ULONG)width : 0u;
                P->Height = Fits ? (ULONG)height : 0u;
                P->Depth = Fits ? 1u : 0u;
                P->InternalFormat = Fits ? (GLenum)internalFormat : 0u;
            }
        }
        else
            Error = Ps4FboDefineFlatMip(State, target, level, internalFormat, width, height, border,
                                        format, type, pixels, NULL);
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glTexImage2D");
        return;
    }
    if (State->CoreProfile && target == GL_TEXTURE_RECTANGLE &&
        (level != 0 || border != 0 ||
         (ULONG)width > PS4OGL_FBO_MAX_DIM || (ULONG)height > PS4OGL_FBO_MAX_DIM))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glTexImage2D");
        return;
    }
    if (target == GL_TEXTURE_2D || target == GL_PROXY_TEXTURE_2D)
    {
        ULONG Limit = Ps4FboMipLevelLimit(GL_TEXTURE_2D, level);
        BOOL CoreDepth = State->CoreProfile && internalFormat == GL_DEPTH_COMPONENT32F;
        GLenum Error = GL_NO_ERROR;
        if (Limit == 0u || width < 0 || height < 0 || (border != 0 && (State->CoreProfile || level != 0)))
            Error = GL_INVALID_VALUE;
        else if (target == GL_PROXY_TEXTURE_2D)
        {
            BOOL Fits = (ULONG)width <= Limit && (ULONG)height <= Limit;
            PS4OGL_PROXY_IMAGE *P = &State->Proxy2D[level];
            P->Width = Fits ? (ULONG)width : 0u;
            P->Height = Fits ? (ULONG)height : 0u;
            P->Depth = Fits ? 1u : 0u;
            P->InternalFormat = Fits ? (GLenum)internalFormat : 0u;
        }
        else if (level != 0 || CoreDepth)
            Error = Ps4FboDefineFlatMip(State, target, level, internalFormat, width, height, border,
                                        format, type, pixels, NULL);
        else if ((ULONG)width > Limit || (ULONG)height > Limit)
            Error = GL_INVALID_VALUE;
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glTexImage2D");
        if (Error != GL_NO_ERROR || target == GL_PROXY_TEXTURE_2D || level != 0 || CoreDepth)
            return;
    }
    if (width < 0 || height < 0)
        return;

    /* Record proxy target probe results for WineD3D capability queries */
    if (target == 0x851B /* GL_PROXY_TEXTURE_CUBE_MAP */ ||
        target == 0x84F7 /* GL_PROXY_TEXTURE_RECTANGLE */ || target == 0x8063 /* GL_PROXY_TEXTURE_1D */)
    {
        if (level == 0 && (ULONG)width <= PS4OGL_FBO_MAX_DIM && (ULONG)height <= PS4OGL_FBO_MAX_DIM)
        {
            State->ProxyWidth = (ULONG)width;
            State->ProxyHeight = (ULONG)height;
            State->ProxyDepth = 1u;
            State->ProxyInternalFormat = (GLenum)internalFormat;
        }
        else
        {
            State->ProxyWidth = 0u;
            State->ProxyHeight = 0u;
            State->ProxyDepth = 0u;
            State->ProxyInternalFormat = 0u;
        }
        return;
    }

    if (level != 0)
        return;

    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
        return;

    if (width > 0 && height > 0 && !Ps4FboIsDepthOrStencilFormat(internalFormat))
    {
        Error = Ps4FboGetUnpackSource(State, target, width, height, format, type, pixels, &Source);
        if (Error != GL_NO_ERROR)
        {
            State->Host.SetError(State->Host.Context, Error, "glTexImage2D");
            return;
        }
    }

    S = Ps4FboTexFaceStorage(Tex, target, TRUE);
    if (!S)
        return;

    if (width == 0 || height == 0)
    {
        Ps4FboFreeStorage(State, S);
        if (target == GL_TEXTURE_2D)
        {
            S->Width = width;
            S->Height = height;
            S->Depth = 1u;
        }
        S->InternalFormat = (GLenum)internalFormat;
        return;
    }

    if (!Ps4FboAllocStorage(State, S, (ULONG)width, (ULONG)height, 1u, (GLenum)internalFormat, FALSE))
        Error = GL_OUT_OF_MEMORY;
    else if (Source.Data)
        Error = Ps4FboUploadSubImage(State, S, 0u, 0u, width, height, format, type, &Source);
    else if (internalFormat == GL_RGB16F || internalFormat == GL_RGB32F)
    {
        /* The spare channel must read as opaque even before the first write. */
        const GLfloat Black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        Error = Ps4FboClearFloatStorage(State, S, Black, FALSE, 0u, 0u, 0u, 0u, 0xFu)
            ? GL_NO_ERROR : GL_INVALID_OPERATION;
    }
    else
        Error = GL_NO_ERROR;
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glTexImage2D");
}

void APIENTRY
Ps4OglFbo_glTexSubImage2D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset,
    GLsizei width, GLsizei height, GLenum format, GLenum type,
    const GLvoid *pixels)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    PPS4OGL_SURFACE_STORAGE S;
    PS4OGL_UNPACK_SOURCE Source;
    GLenum Error;

    if (!State)
        return;

    if (Ps4FboIsMultisampleTexture(target) || Ps4FboIsMultisampleProxy(target) ||
        (State->CoreProfile && (target == GL_TEXTURE_1D || target == GL_TEXTURE_CUBE_MAP)))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glTexSubImage2D");
        return;
    }
    if (target == GL_TEXTURE_1D_ARRAY || (target == GL_TEXTURE_2D && level != 0) ||
        Ps4FboIsCoreDepthLevel2d(State, target, level) ||
        (State->CoreProfile && Ps4FboIsCubeFace(target)))
    {
        BOOL Array = target == GL_TEXTURE_1D_ARRAY;
        GLenum Error = Ps4FboFlatSubImageStorage(State, target, level, xoffset, yoffset, width, height, &S);
        if (Error == GL_NO_ERROR)
            Error = Ps4FboTransferMip(State, S, TRUE, target, xoffset, Array ? 0u : (ULONG)yoffset,
                                      Array ? (ULONG)yoffset : 0u, width, Array ? 1u : (ULONG)height,
                                      Array ? (ULONG)height : 1u, format, type, pixels);
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glTexSubImage2D");
        return;
    }
    if (level != 0)
        return;

    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
        return;

    S = Ps4FboTexFaceStorage(Tex, target, FALSE);
    if (!S || S->IsDepthStencil)
        return;

    if (xoffset < 0 || yoffset < 0 || width < 0 || height < 0 ||
        (ULONG)xoffset > S->Width || (ULONG)width > S->Width - (ULONG)xoffset ||
        (ULONG)yoffset > S->Height || (ULONG)height > S->Height - (ULONG)yoffset)
        Error = GL_INVALID_VALUE;
    else if (width == 0 || height == 0)
        return;
    else
    {
        Error = Ps4FboGetUnpackSource(State, target, width, height, format, type, pixels, &Source);
        if (Error == GL_NO_ERROR && Source.Data)
            Error = Ps4FboUploadSubImage(State, S, xoffset, yoffset, width, height, format, type, &Source);
    }
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glTexSubImage2D");
}

void APIENTRY
Ps4OglFbo_glGetTexImage(
    GLenum target, GLint level, GLenum format, GLenum type, GLvoid *pixels)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    PPS4OGL_SURFACE_STORAGE S;
    PS4OGL_VOLUME_PIXELS Pack;
    BOOL UsePbo;
    size_t Offset, End, RowBytes;
    ULONG Bpp, Unit, SrcPitch, Row;
    ULONG ReadMask = ~0u, ReadFill = 0u;
    ULONG *TmpBgra = NULL, *MaskedRow = NULL;
    const ULONG *Src = NULL;
    UCHAR *OutBase;

    if (!State)
        return;

    if (Ps4FboIsMultisampleTexture(target) || Ps4FboIsMultisampleProxy(target) ||
        (State->CoreProfile && target == GL_TEXTURE_CUBE_MAP))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glGetTexImage");
        return;
    }

    if (Ps4FboIsLayeredMipTexture(target) || (target == GL_TEXTURE_2D && level != 0) ||
        Ps4FboIsCoreDepthLevel2d(State, target, level) ||
        (State->CoreProfile && (target == GL_TEXTURE_1D || Ps4FboIsCubeFace(target))))
    {
        ULONG Bpp, Unit;
        GLenum Error;
        Tex = Ps4FboGetBoundTexForTarget(State, target);
        S = Ps4FboImageMipStorage(Tex, target, level, FALSE);
        if (Ps4FboMipLevelLimit(target, level) == 0u)
            Error = GL_INVALID_VALUE;
        else if (!Tex)
            Error = GL_INVALID_OPERATION;
        else if (S == NULL || S->InternalFormat == 0u)
            Error = Ps4FboVolumePixelType(format, type, &Bpp, &Unit);
        else
            Error = Ps4FboTransferMip(State, S, FALSE, target, 0u, 0u, 0u,
                                      S->Width, S->Height, S->Depth, format, type, pixels);
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glGetTexImage");
        return;
    }
    if (level != 0)
        return;

    UsePbo = State->Host.IsPboBound && State->Host.IsPboBound(State->Host.Context, FALSE);
    if (!UsePbo && !pixels)
        return;

    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
        return;

    S = Ps4FboTexFaceStorage(Tex, target, FALSE);
    if (State->CoreProfile && (!S || !S->IsDepthStencil))
    {
        GLenum Error = Ps4FboValidateCoreColorRead(format, type);
        if (Error != GL_NO_ERROR)
        {
            State->Host.SetError(State->Host.Context, Error, "glGetTexImage");
            return;
        }
        if (S)
            Ps4FboGetColorReadMask(S->InternalFormat, &ReadMask, &ReadFill);
    }
    if (!S || S->Width == 0u || S->Height == 0u)
        return;

    Bpp = Ps4FboBytesPerPixel(format, type);
    Unit = Ps4FboBytesPerPixel(GL_RED, type);
    if (!Ps4FboVolumePixelLayout(State, FALSE, target, S->Width, S->Height, 1u, Bpp, &Pack) ||
        FAILED(SizeTAdd((SIZE_T)(UINT_PTR)pixels, Pack.Skip, &Offset)) ||
        FAILED(SizeTAdd(Offset, Pack.Span, &End)) ||
        FAILED(SizeTMult(S->Width, Bpp, &RowBytes)))
        goto invalid_operation;
    if (UsePbo)
    {
        if (!State->Host.GetPboPtr || (UINT_PTR)pixels % Unit != 0u ||
            !(OutBase = State->Host.GetPboPtr(State->Host.Context, FALSE, Offset, Pack.Span)))
            goto invalid_operation;
    }
    else
    {
        OutBase = (UCHAR *)(UINT_PTR)Offset;
    }

    if (Ps4OglFboFloatFormat(S->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN)
    {
        GLenum Error = Ps4FboReadFloatImage(State, S, 0u, 0u, S->Width, S->Height, format, type,
                                           OutBase, Pack.RowStride);
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glGetTexImage(float)");
        return;
    }
    Ps4FboFlushPendingClear(State, S);
    SrcPitch = S->PitchPixels;
    if (S->MappedVa != NULL)
    {
        if (!Ps4FboWaitSurfaceFence(State, S))
            goto invalid_operation;
        Src = S->MappedVa;
    }
    else if (S->BoHandle != 0u)
    {
        PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
        ULONG StagingPitch = Ps4FboAlignPitch(S->Width);
        ULONGLONG StagingBytes = (ULONGLONG)StagingPitch * (ULONGLONG)S->Height * 4ULL;
        PPS4OGL_FBO_STAGING_SLOT StageSlot = Kmt ? Ps4FboAcquireStagingSlot(State, Kmt, StagingBytes) : NULL;
        if (StageSlot != NULL)
        {
            PS4GPU_ESCAPE_BLT_2D Blt;
            ZeroMemory(&Blt, sizeof(Blt));
            Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
            Blt.DstBoHandle = StageSlot->Bo.Handle;
            Blt.SrcBoHandle = S->BoHandle;
            Blt.DstPitchBytes = StagingPitch * 4u;
            Blt.SrcPitchBytes = S->PitchPixels * 4u;
            Blt.DstX = 0u;
            Blt.DstY = 0u;
            Blt.SrcX = 0u;
            Blt.SrcY = 0u;
            Blt.Width = S->Width;
            Blt.Height = S->Height;
            Blt.BytesPerPixel = 4u;
            Blt.WaitIdle = 1u;
            if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
            {
                if (S->LastFenceRing == PS4GPU_RING_SDMA0)
                    S->LastFence = 0ULL;
                StageSlot->LastFence = 0ULL;
                Src = StageSlot->Va;
                SrcPitch = StagingPitch;
            }
        }
    }

    if (Src == NULL)
    {
        size_t NativeBytes;
        if (FAILED(SizeTMult(S->Width, sizeof(*TmpBgra), &NativeBytes)) ||
            FAILED(SizeTMult(NativeBytes, S->Height, &NativeBytes)) ||
            !(TmpBgra = HeapAlloc(GetProcessHeap(), 0, NativeBytes)))
        {
            State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glGetTexImage");
            return;
        }
        if (!Ps4FboReadStorageRect(State, S, 0u, 0u, 0u, S->Width, S->Height, TmpBgra, S->Width))
        {
            HeapFree(GetProcessHeap(), 0, TmpBgra);
            goto invalid_operation;
        }
        Src = TmpBgra;
        SrcPitch = S->Width;
    }

    if (ReadMask != ~0u)
    {
        MaskedRow = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)S->Width * sizeof(*MaskedRow));
        if (MaskedRow == NULL)
        {
            if (TmpBgra)
                HeapFree(GetProcessHeap(), 0, TmpBgra);
            State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glGetTexImage");
            return;
        }
    }
    for (Row = 0u; Row < S->Height; Row++)
    {
        const ULONG *Native = Src + (SIZE_T)Row * SrcPitch;
        UCHAR *Dst = OutBase + (SIZE_T)Row * Pack.RowStride;
        if (MaskedRow)
        {
            Ps4FboMaskColorRow(MaskedRow, Native, S->Width, ReadMask, ReadFill);
            Native = MaskedRow;
        }
        Ps4FboPackRowFromBgra(Native, Dst, S->Width, format, type);
        if (State->PackSwapBytes && Unit > 1u)
            Ps4FboSwapPixelElements(Dst, RowBytes, Unit);
    }
    if (MaskedRow)
        HeapFree(GetProcessHeap(), 0, MaskedRow);
    if (TmpBgra)
        HeapFree(GetProcessHeap(), 0, TmpBgra);
    return;

invalid_operation:
    State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glGetTexImage");
}

void APIENTRY
Ps4OglFbo_glCopyTexImage2D(
    GLenum target, GLint level, GLenum internalFormat,
    GLint x, GLint y, GLsizei width, GLsizei height, GLint border)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();

    if (!State)
        return;
    if (State->CoreProfile && target == GL_TEXTURE_2D && internalFormat == GL_DEPTH_COMPONENT32F)
    {
        POINT Source = {x, y};
        GLenum Error = Ps4FboDefineFlatMip(State, target, level, internalFormat, width, height, border,
                                         GL_DEPTH_COMPONENT, GL_FLOAT, NULL, &Source);
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glCopyTexImage2D");
        return;
    }
    if (target == GL_TEXTURE_1D_ARRAY ||
        Ps4FboIsMultisampleTexture(target) || Ps4FboIsMultisampleProxy(target) ||
        (State->CoreProfile && (target == GL_TEXTURE_1D || target == GL_TEXTURE_CUBE_MAP)))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glCopyTexImage2D");
        return;
    }
    if ((target == GL_TEXTURE_2D && (level != 0 || Ps4FboReadsFrontColor(State))) ||
        (State->CoreProfile && Ps4FboIsCubeFace(target)))
    {
        POINT Source = {x, y};
        GLenum Error = Ps4FboDefineFlatMip(State, target, level, internalFormat, width, height, border,
                                         GL_RGBA, GL_UNSIGNED_BYTE, NULL, &Source);
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glCopyTexImage2D");
        return;
    }

    Ps4OglFbo_glTexImage2D(target, level, internalFormat, width, height, border, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    Ps4OglFbo_glCopyTexSubImage2D(target, level, 0, 0, x, y, width, height);
}

void APIENTRY
Ps4OglFbo_glCopyTexSubImage2D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset,
    GLint x, GLint y, GLsizei width, GLsizei height)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    PPS4OGL_SURFACE_STORAGE Dst;
    PS4OGL_HW_SURFACE_DESC SrcDesc;
    PPS4KMT_DEVICE Kmt;

    if (!State)
        return;
    if (Ps4FboIsMultisampleTexture(target) || Ps4FboIsMultisampleProxy(target) ||
        (State->CoreProfile && (target == GL_TEXTURE_1D || target == GL_TEXTURE_CUBE_MAP)))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glCopyTexSubImage2D");
        return;
    }
    if (target == GL_TEXTURE_1D_ARRAY ||
        (target == GL_TEXTURE_2D && (level != 0 || Ps4FboReadsFrontColor(State) ||
                                    (State->CoreProfile && State->ReadFbo != 0u))) ||
        Ps4FboIsCoreDepthLevel2d(State, target, level) ||
        (State->CoreProfile && Ps4FboIsCubeFace(target)))
    {
        GLenum Error = Ps4FboFlatSubImageStorage(State, target, level, xoffset, yoffset, width, height, &Dst);
        if (Error == GL_NO_ERROR)
        {
            if (target != GL_TEXTURE_1D_ARRAY)
                Error = Ps4FboCopyImageSub(State, Dst, xoffset, yoffset, 0u, x, y, width, height);
            else if (width == 0 || height == 0)
                Error = Ps4FboCopyImageSub(State, Dst, xoffset, 0u, yoffset, x, y, 0u, 0u);
            else
            {
                ULONG Layer;
                for (Layer = 0u; Layer < (ULONG)height && Error == GL_NO_ERROR; ++Layer)
                {
                    LONGLONG SrcY = (LONGLONG)y + Layer;
                    if (SrcY > MAXLONG)
                        break;
                    Error = Ps4FboCopyImageSub(State, Dst, xoffset, 0u, (ULONG)yoffset + Layer,
                                              x, (GLint)SrcY, width, 1u);
                }
            }
        }
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glCopyTexSubImage2D");
        return;
    }
    if (level != 0 || width <= 0 || height <= 0)
        return;
    if (xoffset < 0 || yoffset < 0)
        return;

    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
        return;
    Dst = Ps4FboTexFaceStorage(Tex, target, FALSE);
    if (!Dst || (ULONG)(xoffset + width) > Dst->Width || (ULONG)(yoffset + height) > Dst->Height)
        return;

    if (!Ps4OglFboGetReadSurface(State, &SrcDesc))
        return;
    if (Ps4OglFboFloatFormat(Dst->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN ||
        Ps4OglFboFloatFormat(SrcDesc.InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN)
    {
        GLenum Error = Ps4FboCopyImageSub(State, Dst, xoffset, yoffset, 0u, x, y, width, height);
        if (Error != GL_NO_ERROR)
            State->Host.SetError(State->Host.Context, Error, "glCopyTexSubImage2D(float)");
        return;
    }

    Dst->InMipSnapshot = FALSE;
    if (Dst->PendingClear)
    {
        if (xoffset == 0 && yoffset == 0 &&
            (ULONG)width == Dst->Width && (ULONG)height == Dst->Height &&
            SrcDesc.BoHandle != 0u && Dst->BoHandle != 0u)
        {
            Dst->PendingClear = FALSE;
        }
        else
        {
            Ps4FboFlushPendingClear(State, Dst);
        }
    }

    Kmt = Ps4FboGetKmt(State);

    /* Fast path: FBO -> Texture same orientation sDMA0 2D copy
     * (KMD orders GFX7->sDMA0 on GPU via POLL_REG_MEM). */
    if (Kmt && !SrcDesc.IsDefaultFb && SrcDesc.BoHandle != 0u && Dst->BoHandle != 0u &&
        SrcDesc.BoHandle != Dst->BoHandle &&
        x >= 0 && y >= 0 &&
        (ULONG)(x + width) <= SrcDesc.Width &&
        (ULONG)(y + height) <= SrcDesc.Height)
    {
        PS4GPU_ESCAPE_BLT_2D Blt;
        ZeroMemory(&Blt, sizeof(Blt));
        Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
        Blt.DstBoHandle = Dst->BoHandle;
        Blt.SrcBoHandle = SrcDesc.BoHandle;
        Blt.DstPitchBytes = Dst->PitchPixels * 4u;
        Blt.SrcPitchBytes = SrcDesc.PitchPixels * 4u;
        Blt.DstX = (ULONG)xoffset;
        Blt.DstY = (ULONG)yoffset;
        Blt.SrcX = (ULONG)x;
        Blt.SrcY = SrcDesc.BaseRow + (ULONG)y;
        Blt.Width = (ULONG)width;
        Blt.Height = (ULONG)height;
        Blt.BytesPerPixel = 4u;
        if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
        {
            Dst->LastFence = Blt.Fence;
            Dst->LastFenceRing = PS4GPU_RING_SDMA0;
            Ps4OglFboMarkReadSurfaceUsed(State, Blt.Fence, PS4GPU_RING_SDMA0);
            return;
        }
    }

    /* Fallback: GPU GFX3D textured quad copy (handles DefaultFb top-down Y-flip and self-copy) */
    if (Dst->BoHandle != 0u && SrcDesc.BoHandle != 0u && State->Host.SubmitQuadEx2)
    {
        PS4OGL_HW_SURFACE_DESC DstDesc, QuadSrc;
        PPS4OGL_FBO_STAGING_SLOT StageSlot = NULL;
        BOOL UsedStaging = FALSE;

        if (Ps4FboFillDescFromStorage(Dst, &DstDesc))
        {
            QuadSrc = SrcDesc;
            if (SrcDesc.IsDefaultFb && State->Host.FlushDefaultFb)
                State->Host.FlushDefaultFb(State->Host.Context, FALSE);

            if (QuadSrc.BoHandle == DstDesc.BoHandle || QuadSrc.BaseRow != 0u)
            {
                ULONGLONG StagingBytes = (ULONGLONG)QuadSrc.PitchPixels * (ULONGLONG)QuadSrc.Height * 4ULL;
                StageSlot = Kmt ? Ps4FboAcquireStagingSlot(State, Kmt, StagingBytes) : NULL;
                if (StageSlot != NULL)
                {
                    PS4GPU_ESCAPE_BLT_2D Blt;
                    ZeroMemory(&Blt, sizeof(Blt));
                    Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
                    Blt.DstBoHandle = StageSlot->Bo.Handle;
                    Blt.SrcBoHandle = QuadSrc.BoHandle;
                    Blt.DstPitchBytes = QuadSrc.PitchPixels * 4u;
                    Blt.SrcPitchBytes = QuadSrc.PitchPixels * 4u;
                    Blt.SrcY = QuadSrc.BaseRow;
                    Blt.Width = QuadSrc.Width;
                    Blt.Height = QuadSrc.Height;
                    Blt.BytesPerPixel = 4u;
                    Blt.WaitIdle = 0u;
                    if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
                    {
                        StageSlot->LastFence = Blt.Fence;
                        StageSlot->LastFenceRing = PS4GPU_RING_SDMA0;
                        Ps4OglFboMarkReadSurfaceUsed(State, Blt.Fence, PS4GPU_RING_SDMA0);
                        QuadSrc.BoHandle = StageSlot->Bo.Handle;
                        QuadSrc.BaseRow = 0u;
                        QuadSrc.LastFence = Blt.Fence;
                        QuadSrc.LastFenceRing = PS4GPU_RING_SDMA0;
                        UsedStaging = TRUE;
                    }
                }
                if (!UsedStaging)
                    return;
            }

            {
                PS4GPU_VERTEX V[6];
                float Dx0 = (2.0f * (float)xoffset / (float)Dst->Width) - 1.0f;
                float Dx1 = (2.0f * (float)(xoffset + width) / (float)Dst->Width) - 1.0f;
                float Dy0 = (2.0f * (float)yoffset / (float)Dst->Height) - 1.0f;
                float Dy1 = (2.0f * (float)(yoffset + height) / (float)Dst->Height) - 1.0f;
                float U0 = (float)x / (float)QuadSrc.Width;
                float U1 = (float)(x + width) / (float)QuadSrc.Width;
                float V0 = QuadSrc.IsDefaultFb
                    ? (1.0f - (float)y / (float)QuadSrc.Height)
                    : ((float)y / (float)QuadSrc.Height);
                float V1 = QuadSrc.IsDefaultFb
                    ? (1.0f - (float)(y + height) / (float)QuadSrc.Height)
                    : ((float)(y + height) / (float)QuadSrc.Height);
                ULONGLONG Fence = 0ULL;
                ULONG Flags = PS4GPU_DRAW_FLAG_Y_UP | PS4GPU_DRAW_FLAG_TEXTURED |
                              PS4GPU_DRAW_FLAG_SCISSOR | PS4GPU_DRAW_FLAG_TEX_NEAREST;

                ZeroMemory(V, sizeof(V));
                V[0].X = Dx0; V[0].Y = Dy0; V[0].W = 1.0f; V[0].R = V[0].G = V[0].B = V[0].A = 1.0f; V[0].U = U0; V[0].V = V0;
                V[1].X = Dx1; V[1].Y = Dy0; V[1].W = 1.0f; V[1].R = V[1].G = V[1].B = V[1].A = 1.0f; V[1].U = U1; V[1].V = V0;
                V[2].X = Dx1; V[2].Y = Dy1; V[2].W = 1.0f; V[2].R = V[2].G = V[2].B = V[2].A = 1.0f; V[2].U = U1; V[2].V = V1;
                V[3] = V[0];
                V[4] = V[2];
                V[5].X = Dx0; V[5].Y = Dy1; V[5].W = 1.0f; V[5].R = V[5].G = V[5].B = V[5].A = 1.0f; V[5].U = U0; V[5].V = V1;

                if (State->Host.SubmitQuadEx2(State->Host.Context, &DstDesc, &QuadSrc, V, 6u, Flags,
                                              (ULONG)xoffset, (ULONG)yoffset, (ULONG)width, (ULONG)height, &Fence))
                {
                    Dst->LastFence = Fence;
                    Dst->LastFenceRing = PS4GPU_RING_GFX;
                    if (UsedStaging)
                    {
                        if (StageSlot != NULL && Fence != 0ULL)
                        {
                            StageSlot->LastFence = Fence;
                            StageSlot->LastFenceRing = PS4GPU_RING_GFX;
                        }
                    }
                    else
                    {
                        Ps4OglFboMarkReadSurfaceUsed(State, Fence, PS4GPU_RING_GFX);
                    }
                    return;
                }
            }
        }
    }
}

void APIENTRY
Ps4OglFbo_glTexParameteri(GLenum target, GLenum pname, GLint param)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;

    if (!State)
        return;
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
        return;

    if (State->CoreProfile && target == GL_TEXTURE_RECTANGLE && !Ps4FboRectangleParamValid(pname, param))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glTexParameteri");
        return;
    }
    if ((Ps4FboIsFlatMipTexture(target) || Ps4FboIsLayeredMipTexture(target)) &&
        (pname == GL_TEXTURE_BASE_LEVEL || pname == GL_TEXTURE_MAX_LEVEL) && param < 0)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glTexParameteri");
        return;
    }

    switch (pname)
    {
        case GL_TEXTURE_MIN_FILTER: Tex->MinFilter = (GLenum)param; break;
        case GL_TEXTURE_MAG_FILTER: Tex->MagFilter = (GLenum)param; break;
        case GL_TEXTURE_WRAP_S: Tex->WrapS = (GLenum)param; break;
        case GL_TEXTURE_WRAP_T: Tex->WrapT = (GLenum)param; break;
        case GL_TEXTURE_WRAP_R: Tex->WrapR = (GLenum)param; break;
        case GL_TEXTURE_BASE_LEVEL: Tex->BaseLevel = param; break;
        case GL_TEXTURE_MAX_LEVEL: Tex->MaxLevel = param; break;
        case GL_TEXTURE_SWIZZLE_R: Tex->Swizzle[0] = param; break;
        case GL_TEXTURE_SWIZZLE_G: Tex->Swizzle[1] = param; break;
        case GL_TEXTURE_SWIZZLE_B: Tex->Swizzle[2] = param; break;
        case GL_TEXTURE_SWIZZLE_A: Tex->Swizzle[3] = param; break;
        case GL_TEXTURE_COMPARE_MODE: Tex->CompareMode = (GLenum)param; break;
        case GL_TEXTURE_COMPARE_FUNC: Tex->CompareFunc = (GLenum)param; break;
        case GL_TEXTURE_MIN_LOD: Tex->MinLod = (GLfloat)param; break;
        case GL_TEXTURE_MAX_LOD: Tex->MaxLod = (GLfloat)param; break;
        case GL_TEXTURE_LOD_BIAS: Tex->LodBias = (GLfloat)param; break;
        case GL_TEXTURE_MAX_ANISOTROPY_EXT: Tex->MaxAniso = (GLfloat)param; break;
        case GL_TEXTURE_SRGB_DECODE_EXT: Tex->SrgbDecode = param; break;
        case GL_GENERATE_MIPMAP: Tex->GenerateMipmap = (param != 0) ? GL_TRUE : GL_FALSE; break;
        default: break;
    }
}

void APIENTRY
Ps4OglFbo_glTexParameterf(GLenum target, GLenum pname, GLfloat param)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;

    if (!State)
        return;
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
        return;

    switch (pname)
    {
        case GL_TEXTURE_MIN_LOD: Tex->MinLod = param; break;
        case GL_TEXTURE_MAX_LOD: Tex->MaxLod = param; break;
        case GL_TEXTURE_LOD_BIAS: Tex->LodBias = param; break;
        case GL_TEXTURE_MAX_ANISOTROPY_EXT: Tex->MaxAniso = param; break;
        default:
            Ps4OglFbo_glTexParameteri(target, pname, (GLint)param);
            break;
    }
}

void APIENTRY
Ps4OglFbo_glTexParameteriv(GLenum target, GLenum pname, const GLint *params)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;

    if (!State || !params)
        return;
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
        return;

    if (pname == GL_TEXTURE_SWIZZLE_RGBA)
    {
        Tex->Swizzle[0] = params[0];
        Tex->Swizzle[1] = params[1];
        Tex->Swizzle[2] = params[2];
        Tex->Swizzle[3] = params[3];
    }
    else if (pname == GL_TEXTURE_BORDER_COLOR)
    {
        for (ULONG I = 0; I < ARRAYSIZE(Tex->BorderColor); ++I)
            Tex->BorderColor[I] = Ps4OglBorderColorFromInt(params[I]);
    }
    else
    {
        Ps4OglFbo_glTexParameteri(target, pname, params[0]);
    }
}

void APIENTRY
Ps4OglFbo_glTexParameterfv(GLenum target, GLenum pname, const GLfloat *params)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;

    if (!State || !params)
        return;
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
        return;

    if (pname == GL_TEXTURE_BORDER_COLOR)
    {
        Tex->BorderColor[0] = params[0];
        Tex->BorderColor[1] = params[1];
        Tex->BorderColor[2] = params[2];
        Tex->BorderColor[3] = params[3];
    }
    else
    {
        Ps4OglFbo_glTexParameterf(target, pname, params[0]);
    }
}

void APIENTRY
Ps4OglFbo_glGetTexParameteriv(GLenum target, GLenum pname, GLint *params)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;

    if (!State || !params)
        return;
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
    {
        *params = 0;
        return;
    }

    switch (pname)
    {
        case GL_TEXTURE_MIN_FILTER: *params = (GLint)Tex->MinFilter; break;
        case GL_TEXTURE_MAG_FILTER: *params = (GLint)Tex->MagFilter; break;
        case GL_TEXTURE_WRAP_S: *params = (GLint)Tex->WrapS; break;
        case GL_TEXTURE_WRAP_T: *params = (GLint)Tex->WrapT; break;
        case GL_TEXTURE_WRAP_R: *params = (GLint)Tex->WrapR; break;
        case GL_TEXTURE_BASE_LEVEL: *params = Tex->BaseLevel; break;
        case GL_TEXTURE_MAX_LEVEL: *params = Tex->MaxLevel; break;
        case GL_TEXTURE_IMMUTABLE_FORMAT: *params = Tex->Immutable ? GL_TRUE : GL_FALSE; break;
        case GL_TEXTURE_IMMUTABLE_LEVELS: *params = Tex->ImmutableLevels; break;
        case GL_TEXTURE_SWIZZLE_R: *params = Tex->Swizzle[0]; break;
        case GL_TEXTURE_SWIZZLE_G: *params = Tex->Swizzle[1]; break;
        case GL_TEXTURE_SWIZZLE_B: *params = Tex->Swizzle[2]; break;
        case GL_TEXTURE_SWIZZLE_A: *params = Tex->Swizzle[3]; break;
        case GL_TEXTURE_SWIZZLE_RGBA:
            params[0] = Tex->Swizzle[0];
            params[1] = Tex->Swizzle[1];
            params[2] = Tex->Swizzle[2];
            params[3] = Tex->Swizzle[3];
            break;
        case GL_TEXTURE_COMPARE_MODE: *params = (GLint)Tex->CompareMode; break;
        case GL_TEXTURE_COMPARE_FUNC: *params = (GLint)Tex->CompareFunc; break;
        case GL_TEXTURE_BORDER_COLOR:
            for (ULONG I = 0; I < ARRAYSIZE(Tex->BorderColor); ++I)
                params[I] = Ps4OglBorderColorToInt(Tex->BorderColor[I]);
            break;
        case GL_TEXTURE_SRGB_DECODE_EXT: *params = Tex->SrgbDecode; break;
        case GL_GENERATE_MIPMAP: *params = (GLint)Tex->GenerateMipmap; break;
        default: *params = 0; break;
    }
}

void APIENTRY
Ps4OglFbo_glGetTexParameterfv(GLenum target, GLenum pname, GLfloat *params)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    GLint Tmp = 0;

    if (!State || !params)
        return;
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (!Tex)
    {
        *params = 0.0f;
        return;
    }

    switch (pname)
    {
        case GL_TEXTURE_MIN_LOD: *params = Tex->MinLod; return;
        case GL_TEXTURE_MAX_LOD: *params = Tex->MaxLod; return;
        case GL_TEXTURE_LOD_BIAS: *params = Tex->LodBias; return;
        case GL_TEXTURE_MAX_ANISOTROPY_EXT: *params = Tex->MaxAniso; return;
        case GL_TEXTURE_BORDER_COLOR:
            params[0] = Tex->BorderColor[0];
            params[1] = Tex->BorderColor[1];
            params[2] = Tex->BorderColor[2];
            params[3] = Tex->BorderColor[3];
            return;
        default:
            Ps4OglFbo_glGetTexParameteriv(target, pname, &Tmp);
            *params = (GLfloat)Tmp;
            return;
    }
}

BOOL
Ps4OglFboGetBufferTextureParameter(PPS4OGL_FBO_STATE State, GLint Level, GLenum Pname, GLint *Value)
{
    const PS4OGL_BUFFER_TEXTURE *Texture;
    const PS4OGL_BUFFER_TEXTURE_FORMAT *Format;
    SIZE_T Size;
    GLuint Name;
    GLenum Error = GL_NO_ERROR;

    if (Level != 0)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glGetTexLevelParameteriv");
        return FALSE;
    }

    EnterCriticalSection(&State->Share->ObjectsLock);
    Texture = Ps4FboBufferTexture(State, State->ActiveTexUnit);
    Format = Texture->Buffer ? Texture->Format : NULL;
    Ps4OglGl3GetTextureBufferData(Texture->Buffer, &Size, NULL, &Name);
    switch (Pname)
    {
        case GL_TEXTURE_BUFFER_DATA_STORE_BINDING: *Value = (GLint)Name; break;
        case GL_TEXTURE_WIDTH: *Value = Format ? (GLint)Ps4FboBufferTextureWidth(Size, Format) : 0; break;
        case GL_TEXTURE_INTERNAL_FORMAT: *Value = Format ? (GLint)Format->InternalFormat : GL_R8; break;
        case GL_TEXTURE_RED_SIZE: *Value = Format ? (GLint)Format->ComponentBytes * 8 : 0; break;
        case GL_TEXTURE_GREEN_SIZE: *Value = Format && Format->Channels >= 2u ? (GLint)Format->ComponentBytes * 8 : 0; break;
        case GL_TEXTURE_BLUE_SIZE:
        case GL_TEXTURE_ALPHA_SIZE: *Value = Format && Format->Channels == 4u ? (GLint)Format->ComponentBytes * 8 : 0; break;
        case GL_TEXTURE_RED_TYPE: *Value = Format ? (GLint)Format->ComponentType : GL_NONE; break;
        case GL_TEXTURE_GREEN_TYPE: *Value = Format && Format->Channels >= 2u ? (GLint)Format->ComponentType : GL_NONE; break;
        case GL_TEXTURE_BLUE_TYPE:
        case GL_TEXTURE_ALPHA_TYPE: *Value = Format && Format->Channels == 4u ? (GLint)Format->ComponentType : GL_NONE; break;
        case GL_TEXTURE_HEIGHT:
        case GL_TEXTURE_DEPTH: *Value = Format ? 1 : 0; break;
        case GL_TEXTURE_DEPTH_TYPE:
        case GL_TEXTURE_DEPTH_SIZE:
        case GL_TEXTURE_STENCIL_SIZE:
        case GL_TEXTURE_SHARED_SIZE:
        case GL_TEXTURE_SAMPLES:
        case GL_TEXTURE_COMPRESSED: *Value = 0; break;
        case GL_TEXTURE_FIXED_SAMPLE_LOCATIONS: *Value = GL_TRUE; break;
        case GL_TEXTURE_COMPRESSED_IMAGE_SIZE: Error = GL_INVALID_OPERATION; break;
        default: Error = GL_INVALID_ENUM; break;
    }
    LeaveCriticalSection(&State->Share->ObjectsLock);
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glGetTexLevelParameteriv");
    return Error == GL_NO_ERROR;
}

BOOL
Ps4OglFboGetMultisampleTextureParameter(
    PPS4OGL_FBO_STATE State, GLenum Target, GLint Level, GLenum Pname, GLint *Value)
{
    GLenum Error = GL_NO_ERROR;

    if (Level != 0)
        Error = GL_INVALID_VALUE;
    else switch (Pname)
    {
        case GL_TEXTURE_WIDTH:
        case GL_TEXTURE_HEIGHT:
        case GL_TEXTURE_DEPTH:
        case GL_TEXTURE_RED_SIZE:
        case GL_TEXTURE_GREEN_SIZE:
        case GL_TEXTURE_BLUE_SIZE:
        case GL_TEXTURE_ALPHA_SIZE:
        case GL_TEXTURE_DEPTH_SIZE:
        case GL_TEXTURE_STENCIL_SIZE:
        case GL_TEXTURE_SHARED_SIZE:
        case GL_TEXTURE_SAMPLES:
        case GL_TEXTURE_COMPRESSED:
            *Value = 0;
            break;
        case GL_TEXTURE_RED_TYPE:
        case GL_TEXTURE_GREEN_TYPE:
        case GL_TEXTURE_BLUE_TYPE:
        case GL_TEXTURE_ALPHA_TYPE:
        case GL_TEXTURE_DEPTH_TYPE:
            *Value = GL_NONE;
            break;
        case GL_TEXTURE_INTERNAL_FORMAT:
            *Value = Ps4FboIsMultisampleProxy(Target) ? 0 : GL_RGBA;
            break;
        case GL_TEXTURE_FIXED_SAMPLE_LOCATIONS:
            *Value = GL_TRUE;
            break;
        case GL_TEXTURE_COMPRESSED_IMAGE_SIZE:
            Error = GL_INVALID_OPERATION;
            break;
        default:
            Error = GL_INVALID_ENUM;
            break;
    }
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glGetTexLevelParameter");
    return Error == GL_NO_ERROR;
}

void APIENTRY
Ps4OglFbo_glGetTexLevelParameteriv(
    GLenum target, GLint level, GLenum pname, GLint *params)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    PPS4OGL_SURFACE_STORAGE S;
    ULONG W = 0u, H = 0u, Dp = 1u;
    GLenum Fmt = 0u;
    GLenum VolumeTarget = target == GL_PROXY_TEXTURE_3D ? GL_TEXTURE_3D :
                          target == GL_PROXY_TEXTURE_2D_ARRAY ? GL_TEXTURE_2D_ARRAY : target;
    BOOL FlatMip;
    BOOL LayeredMip = Ps4FboIsLayeredMipTexture(target);
    BOOL FlatProxy;
    GLint R, G, B, A, D, St;

    if (!State || !params)
        return;
    if (Ps4FboIsMultisampleTexture(target) || Ps4FboIsMultisampleProxy(target))
    {
        Ps4OglFboGetMultisampleTextureParameter(State, target, level, pname, params);
        return;
    }
    if (State->CoreProfile && target == GL_TEXTURE_CUBE_MAP)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glGetTexLevelParameteriv");
        return;
    }
    FlatMip = Ps4FboIsFlatMipTexture(target) || (State->CoreProfile && Ps4FboIsCubeFace(target));
    FlatProxy = target == GL_PROXY_TEXTURE_2D || target == GL_PROXY_TEXTURE_1D_ARRAY ||
                (State->CoreProfile && (target == GL_PROXY_TEXTURE_1D || target == GL_PROXY_TEXTURE_CUBE_MAP));
    if (target == GL_TEXTURE_BUFFER)
    {
        Ps4OglFboGetBufferTextureParameter(State, level, pname, params);
        return;
    }

    if ((FlatMip || FlatProxy || target == GL_TEXTURE_1D_ARRAY) &&
        Ps4FboMipLevelLimit(GL_TEXTURE_2D, level) == 0u)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glGetTexLevelParameteriv");
        return;
    }
    if (level < 0 || level > 14)
    {
        *params = 0;
        return;
    }

    if (FlatProxy)
    {
        const PS4OGL_PROXY_IMAGE *P = target == GL_PROXY_TEXTURE_CUBE_MAP ? &State->ProxyCube[level] :
                                     target == GL_PROXY_TEXTURE_1D_ARRAY ? &State->Proxy1DArray[level] :
                                     target == GL_PROXY_TEXTURE_1D ? &State->Proxy1D[level] : &State->Proxy2D[level];
        W = P->Width;
        H = P->Height;
        Dp = P->Depth;
        Fmt = P->InternalFormat;
    }
    else if (target == GL_PROXY_TEXTURE_3D || target == GL_PROXY_TEXTURE_2D_ARRAY)
    {
        if (Ps4FboMipLevelLimit(VolumeTarget, level) == 0u)
        {
            *params = 0;
            return;
        }
        const PS4OGL_PROXY_IMAGE *P = &State->ProxyVolume[target == GL_PROXY_TEXTURE_2D_ARRAY][level];
        W = P->Width;
        H = P->Height;
        Dp = P->Depth;
        Fmt = P->InternalFormat;
    }
    else if (target == 0x851B /* GL_PROXY_TEXTURE_CUBE_MAP */ ||
             target == 0x84F7 /* GL_PROXY_TEXTURE_RECTANGLE */ || target == 0x8063 /* GL_PROXY_TEXTURE_1D */)
    {
        W = State->ProxyWidth;
        H = State->ProxyHeight;
        Dp = State->ProxyDepth ? State->ProxyDepth : 1u;
        Fmt = State->ProxyInternalFormat;
    }
    else
    {
        Tex = Ps4FboGetBoundTexForTarget(State, target);
        if (!Tex)
        {
            *params = 0;
            return;
        }
        if (FlatMip || LayeredMip)
            S = Ps4FboImageMipStorage(Tex, target, level, FALSE);
        else
            S = Ps4FboTexFaceStorage(Tex, target, FALSE);
        if (!S || ((FlatMip || target == GL_TEXTURE_1D_ARRAY) && S->InternalFormat == 0u) ||
            (!FlatMip && !LayeredMip &&
             (S->Width == 0u || S->Height == 0u)))
        {
            *params = 0;
            return;
        }
        W = S->Width;
        H = target == GL_TEXTURE_1D_ARRAY ? S->Depth : S->Height;
        Dp = target != GL_TEXTURE_1D_ARRAY && (LayeredMip || S->Depth != 0u) ? S->Depth : 1u;
        Fmt = S->InternalFormat;
    }

    if (W > 0u && level > 0 && !FlatMip && !FlatProxy && !LayeredMip && !Ps4FboIsVolumeTexture(VolumeTarget))
    {
        W >>= (ULONG)level;
        if (W == 0u) W = 1u;
        H >>= (ULONG)level;
        if (H == 0u) H = 1u;
    }

    Ps4FboGetFormatChannelBits(Fmt, &R, &G, &B, &A, &D, &St);
    switch (pname)
    {
        case GL_TEXTURE_WIDTH: *params = (GLint)W; break;
        case GL_TEXTURE_HEIGHT: *params = (GLint)H; break;
        case GL_TEXTURE_DEPTH: *params = (GLint)Dp; break;
        case GL_TEXTURE_INTERNAL_FORMAT: *params = (GLint)Fmt; break;
        case GL_TEXTURE_RED_SIZE: *params = R; break;
        case GL_TEXTURE_GREEN_SIZE: *params = G; break;
        case GL_TEXTURE_BLUE_SIZE: *params = B; break;
        case GL_TEXTURE_ALPHA_SIZE: *params = A; break;
        case GL_TEXTURE_DEPTH_SIZE: *params = D; break;
        case GL_TEXTURE_DEPTH_TYPE:
            *params = Fmt == GL_DEPTH_COMPONENT32F ? GL_FLOAT : D ? GL_UNSIGNED_NORMALIZED : GL_NONE;
            break;
        case GL_TEXTURE_STENCIL_SIZE: *params = St; break;
        case GL_TEXTURE_COMPRESSED: *params = Ps4FboIsCompressedFormat(Fmt) ? GL_TRUE : GL_FALSE; break;
        case GL_TEXTURE_COMPRESSED_IMAGE_SIZE: *params = 0; break;
        default: *params = 0; break;
    }
}

void APIENTRY
Ps4OglFbo_glPixelStorei(GLenum pname, GLint param)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();

    if (!State)
        return;

    switch (pname)
    {
        case GL_UNPACK_SWAP_BYTES:
            State->UnpackSwapBytes = param != 0;
            break;
        case GL_PACK_SWAP_BYTES:
            State->PackSwapBytes = param != 0;
            break;
        case GL_UNPACK_ALIGNMENT:
            if (param == 1 || param == 2 || param == 4 || param == 8)
                State->UnpackAlignment = param;
            break;
        case GL_UNPACK_ROW_LENGTH:
            if (param >= 0) State->UnpackRowLength = param;
            break;
        case GL_UNPACK_SKIP_PIXELS:
            if (param >= 0) State->UnpackSkipPixels = param;
            break;
        case GL_UNPACK_SKIP_ROWS:
            if (param >= 0) State->UnpackSkipRows = param;
            break;
        case GL_UNPACK_IMAGE_HEIGHT:
            if (param >= 0) State->UnpackImageHeight = param;
            break;
        case GL_UNPACK_SKIP_IMAGES:
            if (param >= 0) State->UnpackSkipImages = param;
            break;
        case GL_PACK_ALIGNMENT:
            if (param == 1 || param == 2 || param == 4 || param == 8)
                State->PackAlignment = param;
            break;
        case GL_PACK_ROW_LENGTH:
            if (param >= 0) State->PackRowLength = param;
            break;
        case GL_PACK_SKIP_PIXELS:
            if (param >= 0) State->PackSkipPixels = param;
            break;
        case GL_PACK_SKIP_ROWS:
            if (param >= 0) State->PackSkipRows = param;
            break;
        case GL_PACK_IMAGE_HEIGHT:
            if (param >= 0) State->PackImageHeight = param;
            break;
        case GL_PACK_SKIP_IMAGES:
            if (param >= 0) State->PackSkipImages = param;
            break;
        default:
            break;
    }
}

typedef enum _PS4OGL_COLOR_BUFFER_COMMAND
{
    Ps4ColorReadBuffer,
    Ps4ColorDrawBuffer,
    Ps4ColorDrawBuffers
} PS4OGL_COLOR_BUFFER_COMMAND;

static GLenum
Ps4FboValidateColorBuffer(const PS4OGL_FBO_STATE *State, GLuint Binding, GLenum Mode,
                         PS4OGL_COLOR_BUFFER_COMMAND Command)
{
    if (Mode == GL_NONE)
        return GL_NO_ERROR;
    if (Mode >= GL_COLOR_ATTACHMENT0 && Mode <= GL_COLOR_ATTACHMENT31)
    {
        if (Binding == 0u)
            return GL_INVALID_OPERATION;
        if (Mode < GL_COLOR_ATTACHMENT0 + PS4OGL_FBO_MAX_COLOR_ATTACH)
            return GL_NO_ERROR;
        return Command == Ps4ColorDrawBuffer ? GL_INVALID_VALUE : GL_INVALID_OPERATION;
    }

    switch (Mode)
    {
        case GL_FRONT:
        case GL_BACK:
        case GL_LEFT:
        case GL_RIGHT:
        case GL_FRONT_AND_BACK:
            if (Command == Ps4ColorDrawBuffers)
                return GL_INVALID_ENUM;
            break;
        case GL_FRONT_LEFT:
        case GL_FRONT_RIGHT:
        case GL_BACK_LEFT:
        case GL_BACK_RIGHT:
            break;
        default:
            return GL_INVALID_ENUM;
    }
    if (Binding != 0u || Mode == GL_RIGHT || Mode == GL_FRONT_RIGHT || Mode == GL_BACK_RIGHT ||
        (!State->DoubleBuffered && (Mode == GL_BACK || Mode == GL_BACK_LEFT)))
        return GL_INVALID_OPERATION;
    return GL_NO_ERROR;
}

BOOL
Ps4OglFboSetDrawBuffer(GLenum Mode)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();

    if (!State)
        return TRUE;
    if (State->CoreProfile)
    {
        GLenum Error = Ps4FboValidateColorBuffer(State, State->DrawFbo, Mode, Ps4ColorDrawBuffer);
        if (Error != GL_NO_ERROR)
        {
            State->Host.SetError(State->Host.Context, Error, "glDrawBuffer");
            return FALSE;
        }
    }
    if (State->DrawFbo == 0u)
    {
        ZeroMemory(State->DefaultDrawBuffers, sizeof(State->DefaultDrawBuffers));
        State->DefaultDrawBuffers[0] = Mode;
    }
    else
    {
        PPS4OGL_FRAMEBUFFER_OBJ Fbo = Ps4FboFindFbo(State, State->DrawFbo, FALSE);
        if (Fbo)
        {
            Fbo->DrawBuffers[0] = Mode;
            Fbo->DrawBufferCount = 1;
        }
    }
    return TRUE;
}

BOOL
Ps4OglFboSetReadBuffer(GLenum Mode)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();

    if (!State)
        return TRUE;
    if (State->CoreProfile)
    {
        GLenum Error = Ps4FboValidateColorBuffer(State, State->ReadFbo, Mode, Ps4ColorReadBuffer);
        if (Error != GL_NO_ERROR)
        {
            State->Host.SetError(State->Host.Context, Error, "glReadBuffer");
            return FALSE;
        }
    }
    if (State->ReadFbo == 0u)
    {
        State->DefaultReadBuffer = Mode;
    }
    else
    {
        PPS4OGL_FRAMEBUFFER_OBJ Fbo = Ps4FboFindFbo(State, State->ReadFbo, FALSE);
        if (Fbo)
            Fbo->ReadBuffer = Mode;
    }
    return TRUE;
}

/* =========================================================================
 * ARB / EXT / Core Renderbuffer, Framebuffer, Blit, Mipmap, DrawBuffers
 * ========================================================================= */

static void APIENTRY
Ps4Fbo_glGenRenderbuffers(GLsizei n, GLuint *renderbuffers)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    GLsizei i;

    if (!State || n <= 0 || !renderbuffers)
        return;

    EnterCriticalSection(&State->Share->ObjectsLock);
    for (i = 0; i < n; i++)
    {
        GLuint Id;
        do
        {
            Id = State->Share->NextRboId++;
        } while (Id == 0u || Ps4FboFindRboLocked(State, Id, FALSE) != NULL);
        if (!Ps4FboFindRboLocked(State, Id, TRUE))
            break;
        renderbuffers[i] = Id;
    }
    LeaveCriticalSection(&State->Share->ObjectsLock);
    if (i < n)
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glGenRenderbuffers");
}

static void APIENTRY
Ps4Fbo_glDeleteRenderbuffers(GLsizei n, const GLuint *renderbuffers)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    GLsizei i;

    if (!State || n <= 0 || !renderbuffers)
        return;

    EnterCriticalSection(&State->Share->ObjectsLock);
    for (i = 0; i < n; i++)
    {
        GLuint Id = renderbuffers[i];
        PPS4OGL_RENDERBUFFER_OBJ R;
        R = Ps4FboFindRboLocked(State, Id, FALSE);
        if (!R)
            continue;
        if (State->BoundRbo == R)
        {
            State->BoundRbo = NULL;
            Ps4FboReleaseRenderbufferLocked(State, R);
        }

        Ps4FboDetachBoundObject(State, GL_RENDERBUFFER, (ULONG)(R - State->Share->Renderbuffers) + 1u);
        R->NameDeleted = TRUE;
        if (R->RetainCount == 0u)
        {
            Ps4FboFreeStorage(State, &R->Storage);
            R->Used = FALSE;
        }
    }
    LeaveCriticalSection(&State->Share->ObjectsLock);
}

static void APIENTRY
Ps4Fbo_glBindRenderbuffer(GLenum target, GLuint renderbuffer)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_RENDERBUFFER_OBJ R = NULL;

    if (!State || target != GL_RENDERBUFFER)
        return;

    EnterCriticalSection(&State->Share->ObjectsLock);
    if (renderbuffer != 0u)
    {
        R = Ps4FboFindRboLocked(State, renderbuffer, !State->CoreProfile);
        if (!R)
        {
            LeaveCriticalSection(&State->Share->ObjectsLock);
            State->Host.SetError(State->Host.Context,
                                 State->CoreProfile ? GL_INVALID_OPERATION : GL_OUT_OF_MEMORY,
                                 "glBindRenderbuffer");
            return;
        }
        R->EverBound = TRUE;
        R->RetainCount++;
    }
    if (State->BoundRbo)
        Ps4FboReleaseRenderbufferLocked(State, State->BoundRbo);
    State->BoundRbo = R;
    LeaveCriticalSection(&State->Share->ObjectsLock);
}

static GLboolean APIENTRY
Ps4Fbo_glIsRenderbuffer(GLuint renderbuffer)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_RENDERBUFFER_OBJ R;
    GLboolean Found;

    if (!State || renderbuffer == 0u)
        return GL_FALSE;
    EnterCriticalSection(&State->Share->ObjectsLock);
    R = Ps4FboFindRboLocked(State, renderbuffer, FALSE);
    Found = (R && R->EverBound) ? GL_TRUE : GL_FALSE;
    LeaveCriticalSection(&State->Share->ObjectsLock);
    return Found;
}

static void APIENTRY
Ps4Fbo_glRenderbufferStorageMultisample(
    GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_RENDERBUFFER_OBJ R;

    if (!State)
        return;
    if (target != GL_RENDERBUFFER)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glRenderbufferStorage");
        return;
    }
    if (!State->BoundRbo)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glRenderbufferStorage");
        return;
    }
    if (samples < 0 || samples > PS4OGL_FBO_MAX_SAMPLES ||
        (ULONG)width > PS4OGL_FBO_MAX_DIM || (ULONG)height > PS4OGL_FBO_MAX_DIM)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glRenderbufferStorage");
        return;
    }

    R = State->BoundRbo;
    if (width == 0 || height == 0)
    {
        Ps4FboFreeStorage(State, &R->Storage);
        R->Storage.Width = width;
        R->Storage.Height = height;
        R->Storage.InternalFormat = internalformat;
        return;
    }

    if (!Ps4FboAllocStorage(State, &R->Storage, (ULONG)width, (ULONG)height, 1u, internalformat, FALSE))
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glRenderbufferStorage");
}

static void APIENTRY
Ps4Fbo_glRenderbufferStorage(
    GLenum target, GLenum internalformat, GLsizei width, GLsizei height)
{
    Ps4Fbo_glRenderbufferStorageMultisample(target, 0, internalformat, width, height);
}

static void APIENTRY
Ps4Fbo_glGetRenderbufferParameteriv(GLenum target, GLenum pname, GLint *params)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_RENDERBUFFER_OBJ R;
    GLint RBits, GBits, BBits, ABits, DBits, SBits;

    if (!State || !params || target != GL_RENDERBUFFER)
        return;
    R = State->BoundRbo;
    if (!R)
    {
        *params = 0;
        return;
    }

    Ps4FboGetFormatChannelBits(R->Storage.InternalFormat, &RBits, &GBits, &BBits, &ABits, &DBits, &SBits);
    switch (pname)
    {
        case GL_RENDERBUFFER_WIDTH: *params = (GLint)R->Storage.Width; break;
        case GL_RENDERBUFFER_HEIGHT: *params = (GLint)R->Storage.Height; break;
        case GL_RENDERBUFFER_INTERNAL_FORMAT: *params = (GLint)R->Storage.InternalFormat; break;
        case GL_RENDERBUFFER_RED_SIZE: *params = RBits; break;
        case GL_RENDERBUFFER_GREEN_SIZE: *params = GBits; break;
        case GL_RENDERBUFFER_BLUE_SIZE: *params = BBits; break;
        case GL_RENDERBUFFER_ALPHA_SIZE: *params = ABits; break;
        case GL_RENDERBUFFER_DEPTH_SIZE: *params = DBits; break;
        case GL_RENDERBUFFER_STENCIL_SIZE: *params = SBits; break;
        case GL_RENDERBUFFER_SAMPLES: *params = 0; break;
        default: *params = 0; break;
    }
}

static void APIENTRY
Ps4Fbo_glGenFramebuffers(GLsizei n, GLuint *framebuffers)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    GLsizei i;

    if (!State || n <= 0 || !framebuffers)
        return;

    for (i = 0; i < n; i++)
    {
        GLuint Id = State->NextFboId++;
        if (Id == 0u) Id = State->NextFboId++;
        while (Ps4FboFindFbo(State, Id, FALSE) != NULL)
            Id = State->NextFboId++;
        Ps4FboFindFbo(State, Id, TRUE);
        framebuffers[i] = Id;
    }
}

static void APIENTRY
Ps4Fbo_glDeleteFramebuffers(GLsizei n, const GLuint *framebuffers)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    GLsizei i;

    if (!State || n <= 0 || !framebuffers)
        return;

    for (i = 0; i < n; i++)
    {
        GLuint Id = framebuffers[i];
        PPS4OGL_FRAMEBUFFER_OBJ F;
        if (Id == 0u)
            continue;
        if (State->DrawFbo == Id)
            State->DrawFbo = 0u;
        if (State->ReadFbo == Id)
            State->ReadFbo = 0u;
        F = Ps4FboFindFbo(State, Id, FALSE);
        if (F)
        {
            Ps4FboReleaseFramebufferAttachments(State, F);
            F->Used = FALSE;
            F->Id = 0u;
        }
    }
}

static BOOL
Ps4FboIsFramebufferTarget(GLenum Target)
{
    return Target == GL_FRAMEBUFFER || Target == GL_DRAW_FRAMEBUFFER || Target == GL_READ_FRAMEBUFFER;
}

static void APIENTRY
Ps4Fbo_glBindFramebuffer(GLenum target, GLuint framebuffer)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_FRAMEBUFFER_OBJ Fbo = NULL;

    if (!State)
        return;

    if (!Ps4FboIsFramebufferTarget(target))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glBindFramebuffer");
        return;
    }
    if (framebuffer != 0u)
    {
        Fbo = Ps4FboFindFbo(State, framebuffer, !State->CoreProfile);
        if (!Fbo)
        {
            State->Host.SetError(State->Host.Context,
                                 State->CoreProfile ? GL_INVALID_OPERATION : GL_OUT_OF_MEMORY,
                                 "glBindFramebuffer");
            return;
        }
    }
    if ((target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) &&
        State->DrawFbo != framebuffer)
        Ps4OglFboFlushDrawPendingClear(State);

    if (Fbo)
        Fbo->EverBound = TRUE;

    if (target == GL_FRAMEBUFFER)
    {
        State->DrawFbo = framebuffer;
        State->ReadFbo = framebuffer;
    }
    else if (target == GL_DRAW_FRAMEBUFFER)
    {
        State->DrawFbo = framebuffer;
    }
    else if (target == GL_READ_FRAMEBUFFER)
    {
        State->ReadFbo = framebuffer;
    }
}

static GLboolean APIENTRY
Ps4Fbo_glIsFramebuffer(GLuint framebuffer)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_FRAMEBUFFER_OBJ F;

    if (!State || framebuffer == 0u)
        return GL_FALSE;
    F = Ps4FboFindFbo(State, framebuffer, FALSE);
    return (F && F->EverBound) ? GL_TRUE : GL_FALSE;
}

static PPS4OGL_FRAMEBUFFER_OBJ
Ps4FboGetBoundFboForTarget(PPS4OGL_FBO_STATE State, GLenum target)
{
    GLuint Id = (target == GL_READ_FRAMEBUFFER) ? State->ReadFbo : State->DrawFbo;
    if (Id == 0u)
        return NULL;
    return Ps4FboFindFbo(State, Id, FALSE);
}

static VOID
Ps4FboSetAttachment(
    PPS4OGL_FBO_STATE State,
    PPS4OGL_FRAMEBUFFER_OBJ Fbo,
    GLenum attachment,
    GLenum objType,
    GLuint objName,
    GLenum textarget,
    GLint level,
    GLint layer)
{
    PS4OGL_FBO_ATTACH Att;
    PS4OGL_FBO_ATTACH *Bindings[2];
    ULONG Count = 1u, i;

    if (attachment >= GL_COLOR_ATTACHMENT0 &&
        attachment < GL_COLOR_ATTACHMENT0 + PS4OGL_FBO_MAX_COLOR_ATTACH)
        Bindings[0] = &Fbo->Color[attachment - GL_COLOR_ATTACHMENT0];
    else if (attachment == GL_DEPTH_ATTACHMENT)
        Bindings[0] = &Fbo->Depth;
    else if (attachment == GL_STENCIL_ATTACHMENT)
        Bindings[0] = &Fbo->Stencil;
    else if (attachment == GL_DEPTH_STENCIL_ATTACHMENT)
    {
        Bindings[0] = &Fbo->Depth;
        Bindings[1] = &Fbo->Stencil;
        Count = 2u;
    }
    else
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glFramebuffer attachment");
        return;
    }

    ZeroMemory(&Att, sizeof(Att));
    if (objName != 0u)
    {
        EnterCriticalSection(&State->Share->ObjectsLock);
        if (objType == GL_TEXTURE)
        {
            PPS4OGL_TEXTURE_OBJ T = Ps4FboFindTexLocked(State, objName, FALSE);
            if (T && T->EverBound)
            {
                Att.ObjectSlot = (ULONG)(T - State->Share->Textures) + 1u;
                T->RetainCount += Count;
            }
        }
        else
        {
            PPS4OGL_RENDERBUFFER_OBJ R = Ps4FboFindRboLocked(State, objName, FALSE);
            if (R && R->EverBound)
            {
                Att.ObjectSlot = (ULONG)(R - State->Share->Renderbuffers) + 1u;
                R->RetainCount += Count;
            }
        }
        LeaveCriticalSection(&State->Share->ObjectsLock);
        if (Att.ObjectSlot == 0u)
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glFramebuffer attachment");
            return;
        }
        Att.ObjectType = objType;
        Att.ObjectName = objName;
        Att.Textarget = textarget;
        Att.Level = level;
        Att.Layer = layer;
    }

    for (i = 0u; i < Count; ++i)
    {
        Ps4FboReleaseAttachment(State, Bindings[i]);
        *Bindings[i] = Att;
    }
}

static GLenum
Ps4FboValidateAttachmentPoint(
    PPS4OGL_FBO_STATE State, GLenum Target, GLenum Attachment, PPS4OGL_FRAMEBUFFER_OBJ *Fbo)
{
    if (!Ps4FboIsFramebufferTarget(Target) ||
        ((Attachment < GL_COLOR_ATTACHMENT0 || Attachment >= GL_COLOR_ATTACHMENT0 + PS4OGL_FBO_MAX_COLOR_ATTACH) &&
         Attachment != GL_DEPTH_ATTACHMENT && Attachment != GL_STENCIL_ATTACHMENT &&
         Attachment != GL_DEPTH_STENCIL_ATTACHMENT))
        return GL_INVALID_ENUM;
    *Fbo = Ps4FboGetBoundFboForTarget(State, Target);
    return *Fbo ? GL_NO_ERROR : GL_INVALID_OPERATION;
}

static void
Ps4FboAttachSpecifiedTexture(
    PPS4OGL_FBO_STATE State, GLenum Target, GLenum Attachment, GLenum TextureTarget,
    GLuint Texture, GLint Level, GLint Layer, LPCSTR Where)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    PPS4OGL_TEXTURE_OBJ Tex;
    GLenum Error = Ps4FboValidateAttachmentPoint(State, Target, Attachment, &Fbo);

    EnterCriticalSection(&State->Share->ObjectsLock);
    if (Error == GL_NO_ERROR && Texture != 0u)
    {
        Tex = Ps4FboFindTexLocked(State, Texture, FALSE);
        if (!Tex || !Tex->EverBound ||
            Tex->Target != (Ps4FboIsCubeFace(TextureTarget) ? GL_TEXTURE_CUBE_MAP : TextureTarget))
            Error = GL_INVALID_OPERATION;
        else if ((TextureTarget == GL_TEXTURE_RECTANGLE || TextureTarget == GL_TEXTURE_2D_MULTISAMPLE)
                     ? Level != 0 : Ps4FboMipLevelLimit(TextureTarget, Level) == 0u)
            Error = GL_INVALID_VALUE;
        else if (TextureTarget == GL_TEXTURE_3D && (ULONG)Layer >= PS4OGL_FBO_MAX_VOLUME_DIM)
            Error = GL_INVALID_VALUE;
    }
    if (Error == GL_NO_ERROR)
        Ps4FboSetAttachment(State, Fbo, Attachment, GL_TEXTURE, Texture, TextureTarget, Level, Layer);
    LeaveCriticalSection(&State->Share->ObjectsLock);
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, Where);
}

static void
Ps4FboFramebufferTextureFlat(
    GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level, BOOL OneDim)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    const char *Where = OneDim ? "glFramebufferTexture1D" : "glFramebufferTexture2D";

    if (!State)
        return;
    if (State->CoreProfile)
    {
        if (texture != 0u &&
            (OneDim ? textarget != GL_TEXTURE_1D :
             textarget != GL_TEXTURE_2D && textarget != GL_TEXTURE_RECTANGLE &&
             textarget != GL_TEXTURE_2D_MULTISAMPLE && !Ps4FboIsCubeFace(textarget)))
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, Where);
            return;
        }
        Ps4FboAttachSpecifiedTexture(State, target, attachment, textarget, texture, level, 0, Where);
        return;
    }
    if (texture != 0u && Ps4FboIsFlatMipTexture(textarget) &&
        Ps4FboMipLevelLimit(textarget, level) == 0u)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, Where);
        return;
    }
    Fbo = Ps4FboGetBoundFboForTarget(State, target);
    if (!Fbo)
        return;

    Ps4FboSetAttachment(State, Fbo, attachment, GL_TEXTURE, texture, textarget, level, 0);
}

static void APIENTRY
Ps4Fbo_glFramebufferTexture2D(
    GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level)
{
    Ps4FboFramebufferTextureFlat(target, attachment, textarget, texture, level, FALSE);
}

static void APIENTRY
Ps4Fbo_glFramebufferTexture1D(
    GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level)
{
    Ps4FboFramebufferTextureFlat(target, attachment, textarget, texture, level, TRUE);
}

static void APIENTRY
Ps4Fbo_glFramebufferTexture3D(
    GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level, GLint zoffset)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;

    if (!State)
        return;
    if (State->CoreProfile)
    {
        if (texture != 0u && textarget != GL_TEXTURE_3D)
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glFramebufferTexture3D");
            return;
        }
        Ps4FboAttachSpecifiedTexture(State, target, attachment, textarget, texture, level, zoffset,
                                     "glFramebufferTexture3D");
        return;
    }
    if (textarget == GL_TEXTURE_1D_ARRAY && texture != 0u)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glFramebufferTexture3D");
        return;
    }
    if (texture != 0u && zoffset < 0)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glFramebufferTexture3D");
        return;
    }
    Fbo = Ps4FboGetBoundFboForTarget(State, target);
    if (!Fbo)
        return;

    Ps4FboSetAttachment(State, Fbo, attachment, GL_TEXTURE, texture, textarget, level, zoffset);
}

static GLenum
Ps4FboValidateTextureAttachment(
    PPS4OGL_FBO_STATE State, GLenum Target, GLenum Attachment, GLuint Texture, GLint Level,
    BOOL SingleLayer, PPS4OGL_FRAMEBUFFER_OBJ *Fbo, PPS4OGL_TEXTURE_OBJ *Tex)
{
    GLenum TextureTarget;
    GLenum Error = Ps4FboValidateAttachmentPoint(State, Target, Attachment, Fbo);

    if (Error != GL_NO_ERROR)
        return Error;

    *Tex = Texture != 0u ? Ps4FboFindTexLocked(State, Texture, FALSE) : NULL;
    if (Texture == 0u)
        return GL_NO_ERROR;
    if (*Tex == NULL || !(*Tex)->EverBound)
        return SingleLayer ? GL_INVALID_OPERATION : GL_INVALID_VALUE;
    TextureTarget = (*Tex)->Target;
    if (TextureTarget == GL_TEXTURE_BUFFER ||
        (SingleLayer && !Ps4FboIsLayeredMipTexture(TextureTarget) &&
         TextureTarget != GL_TEXTURE_2D_MULTISAMPLE_ARRAY))
        return GL_INVALID_OPERATION;
    if (TextureTarget == GL_TEXTURE_RECTANGLE || Ps4FboIsMultisampleTexture(TextureTarget))
        return Level == 0 ? GL_NO_ERROR : GL_INVALID_VALUE;
    if (Ps4FboMipLevelLimit(TextureTarget, Level) == 0u)
        return GL_INVALID_VALUE;
    return GL_NO_ERROR;
}

static void APIENTRY
Ps4Fbo_glFramebufferTextureLayer(
    GLenum target, GLenum attachment, GLuint texture, GLint level, GLint layer)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    PPS4OGL_TEXTURE_OBJ Tex;
    GLenum Error;

    if (!State)
        return;
    EnterCriticalSection(&State->Share->ObjectsLock);
    Error = Ps4FboValidateTextureAttachment(State, target, attachment, texture, level, TRUE, &Fbo, &Tex);
    if (Error == GL_NO_ERROR && Tex != NULL && (ULONG)layer >= PS4OGL_FBO_MAX_VOLUME_DIM)
        Error = GL_INVALID_VALUE;
    if (Error != GL_NO_ERROR)
    {
        LeaveCriticalSection(&State->Share->ObjectsLock);
        State->Host.SetError(State->Host.Context, Error, "glFramebufferTextureLayer");
        return;
    }

    Ps4FboSetAttachment(State, Fbo, attachment, GL_TEXTURE, texture, Tex != NULL ? Tex->Target : 0u, level, layer);
    LeaveCriticalSection(&State->Share->ObjectsLock);
}

static void APIENTRY
Ps4Fbo_glFramebufferTexture(
    GLenum target, GLenum attachment, GLuint texture, GLint level)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    PPS4OGL_TEXTURE_OBJ Tex;
    GLenum Error, Textarget;
    BOOL Layered;

    if (!State)
        return;
    EnterCriticalSection(&State->Share->ObjectsLock);
    Error = Ps4FboValidateTextureAttachment(State, target, attachment, texture, level, FALSE, &Fbo, &Tex);
    if (Error != GL_NO_ERROR)
    {
        LeaveCriticalSection(&State->Share->ObjectsLock);
        State->Host.SetError(State->Host.Context, Error, "glFramebufferTexture");
        return;
    }

    Textarget = Tex != NULL ? Tex->Target : 0u;
    Layered = Ps4FboIsLayeredMipTexture(Textarget) || Textarget == GL_TEXTURE_CUBE_MAP ||
              Textarget == GL_TEXTURE_2D_MULTISAMPLE_ARRAY ||
              Textarget == GL_TEXTURE_CUBE_MAP_ARRAY;
    Ps4FboSetAttachment(State, Fbo, attachment, GL_TEXTURE, texture, Textarget, level, Layered ? -1 : 0);
    LeaveCriticalSection(&State->Share->ObjectsLock);
}

static void APIENTRY
Ps4Fbo_glFramebufferRenderbuffer(
    GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    GLenum Error;

    if (!State)
        return;
    Error = Ps4FboValidateAttachmentPoint(State, target, attachment, &Fbo);
    if (Error == GL_NO_ERROR && renderbuffer != 0u && renderbuffertarget != GL_RENDERBUFFER)
        Error = GL_INVALID_ENUM;
    if (Error != GL_NO_ERROR)
    {
        State->Host.SetError(State->Host.Context, Error, "glFramebufferRenderbuffer");
        return;
    }

    Ps4FboSetAttachment(State, Fbo, attachment, GL_RENDERBUFFER, renderbuffer, 0u, 0, 0);
}

GLenum
Ps4OglFboCheckFramebufferStatus(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLenum target)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    ULONG i;
    GLenum LayeredTarget = 0u;
    BOOL HasNonLayered = FALSE;

    if (!State)
        return GL_FRAMEBUFFER_COMPLETE;

    {
        GLuint Id = (target == GL_READ_FRAMEBUFFER) ? State->ReadFbo : State->DrawFbo;
        if (Id == 0u)
            return GL_FRAMEBUFFER_COMPLETE;
        Fbo = Ps4FboFindFbo(State, Id, FALSE);
        if (!Fbo)
            return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
    }

    for (i = 0u; i < PS4OGL_FBO_MAX_COLOR_ATTACH; i++)
    {
        const PS4OGL_FBO_ATTACH *Att = &Fbo->Color[i];
        if (Att->ObjectName != 0u)
        {
            PPS4OGL_SURFACE_STORAGE S = Ps4FboResolveAttachmentStorage(State, Att);
            if (Att->Layer < 0)
            {
                if (Att->Textarget == GL_TEXTURE_CUBE_MAP)
                {
                    PPS4OGL_SURFACE_STORAGE Faces[PS4OGL_CUBE_FACES];
                    if (!Ps4FboGetCubeLevel(&State->Share->Textures[Att->ObjectSlot - 1u], Att->Level, Faces))
                        return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
                }
                else if (!Ps4FboIsLayeredMipTexture(Att->Textarget) &&
                         Att->Textarget != GL_TEXTURE_2D_MULTISAMPLE_ARRAY)
                    return GL_FRAMEBUFFER_UNSUPPORTED;
                if (LayeredTarget != 0u && LayeredTarget != Att->Textarget)
                    return GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS;
                LayeredTarget = Att->Textarget;
            }
            else
                HasNonLayered = TRUE;
            if (!S || S->Width == 0u || S->Height == 0u)
                return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
            if (S->IsDepthStencil)
                return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
            if (Ps4FboIsCompressedFormat(S->InternalFormat) ||
                !Ps4FboIsSupportedColorFboFormat(S->InternalFormat))
                return GL_FRAMEBUFFER_UNSUPPORTED;
        }
    }
    if (Fbo->Depth.ObjectName != 0u)
    {
        PPS4OGL_SURFACE_STORAGE S = Ps4FboResolveAttachmentStorage(State, &Fbo->Depth);
        GLint R, G, B, A, DepthBits, StencilBits;
        if (Fbo->Depth.Layer < 0)
            return GL_FRAMEBUFFER_UNSUPPORTED;
        if (!S || S->Width == 0u || S->Height == 0u)
            return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        Ps4FboGetFormatChannelBits(S->InternalFormat, &R, &G, &B, &A, &DepthBits, &StencilBits);
        if (DepthBits == 0)
            return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        HasNonLayered = TRUE;
    }
    if (Fbo->Stencil.ObjectName != 0u)
    {
        PPS4OGL_SURFACE_STORAGE S = Ps4FboResolveAttachmentStorage(State, &Fbo->Stencil);
        GLint R, G, B, A, DepthBits, StencilBits;
        if (Fbo->Stencil.Layer < 0)
            return GL_FRAMEBUFFER_UNSUPPORTED;
        if (!S || S->Width == 0u || S->Height == 0u)
            return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        Ps4FboGetFormatChannelBits(S->InternalFormat, &R, &G, &B, &A, &DepthBits, &StencilBits);
        if (StencilBits == 0)
            return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        HasNonLayered = TRUE;
    }

    if (LayeredTarget != 0u && HasNonLayered)
        return GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS;
    if (LayeredTarget == 0u && !HasNonLayered)
        return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
    if (target != GL_READ_FRAMEBUFFER)
    {
        ULONG Active = 0u;
        BOOL Float = FALSE;
        for (i = 0u; i < (ULONG)Fbo->DrawBufferCount; ++i)
        {
            PPS4OGL_SURFACE_STORAGE S = Ps4FboGetFboDrawStorage(State, Fbo->Id, (GLint)i, NULL);
            if (!S)
                continue;
            ++Active;
            Float |= Ps4OglFboFloatFormat(S->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN;
            /* The kernel MRT command accepts only BGRA8, so a float target must be alone in slot 0. */
            if (Float && (Active > 1u || i != 0u))
                return GL_FRAMEBUFFER_UNSUPPORTED;
        }
    }
    if (State->CoreProfile)
    {
        for (i = 0u; i < (ULONG)Fbo->DrawBufferCount; ++i)
        {
            GLenum Buffer = Fbo->DrawBuffers[i];
            ULONG Slot = Buffer - GL_COLOR_ATTACHMENT0;
            if (Buffer != GL_NONE &&
                (Slot >= PS4OGL_FBO_MAX_COLOR_ATTACH || Fbo->Color[Slot].ObjectName == 0u))
                return GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER;
        }
        if (Fbo->ReadBuffer != GL_NONE)
        {
            ULONG Slot = Fbo->ReadBuffer - GL_COLOR_ATTACHMENT0;
            if (Slot >= PS4OGL_FBO_MAX_COLOR_ATTACH || Fbo->Color[Slot].ObjectName == 0u)
                return GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER;
        }
    }
    return GL_FRAMEBUFFER_COMPLETE;
}

static GLenum APIENTRY
Ps4Fbo_glCheckFramebufferStatus(GLenum target)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();

    if (State && !Ps4FboIsFramebufferTarget(target))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glCheckFramebufferStatus");
        return 0;
    }
    return Ps4OglFboCheckFramebufferStatus(State, target);
}

static PPS4OGL_SURFACE_STORAGE
Ps4FboGetSingleSampleDsAttachment(
    PPS4OGL_FBO_STATE State,
    const PS4OGL_FBO_ATTACH *Att)
{
    PPS4OGL_SURFACE_STORAGE S;

    if (Att->Layer > 0 ||
        Att->Textarget == GL_TEXTURE_2D_MULTISAMPLE ||
        Att->Textarget == GL_TEXTURE_2D_MULTISAMPLE_ARRAY)
    {
        return NULL;
    }
    S = Ps4FboResolveAttachmentStorage(State, Att);
    return Att->Level == 0 || (S && S->InternalFormat == GL_DEPTH_COMPONENT32F) ? S : NULL;
}

GLenum
Ps4OglFboGetReadDepthStencilSurface(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLenum Format,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo = Ps4FboFindFbo(State, State->ReadFbo, FALSE);
    PPS4OGL_SURFACE_STORAGE Surface;
    GLint R, G, B, A, DepthBits, StencilBits;

    if (Fbo == NULL || Ps4OglFboCheckFramebufferStatus(State, GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return GL_INVALID_FRAMEBUFFER_OPERATION;
    Surface = Ps4FboGetSingleSampleDsAttachment(State, Format == GL_STENCIL_INDEX ? &Fbo->Stencil : &Fbo->Depth);
    if (Surface == NULL || !Surface->IsDepthStencil ||
        !Ps4FboFillDescFromStorage(Surface, OutDesc))
    {
        return GL_INVALID_OPERATION;
    }
    Ps4FboGetFormatChannelBits(Surface->InternalFormat, &R, &G, &B, &A, &DepthBits, &StencilBits);
    if ((Format != GL_STENCIL_INDEX && DepthBits == 0) ||
        (Format != GL_DEPTH_COMPONENT && (StencilBits == 0 || StencilBits > 8)) ||
        (Format == GL_DEPTH_STENCIL && Ps4FboGetSingleSampleDsAttachment(State, &Fbo->Stencil) != Surface))
    {
        return GL_INVALID_OPERATION;
    }
    return GL_NO_ERROR;
}

static void APIENTRY
Ps4Fbo_glGetFramebufferAttachmentParameteriv(
    GLenum target, GLenum attachment, GLenum pname, GLint *params)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    const PS4OGL_FBO_ATTACH *Att = NULL;
    PPS4OGL_SURFACE_STORAGE S = NULL;
    GLint R = 0, G = 0, B = 0, A = 0, D = 0, St = 0;
    const char *Where = "glGetFramebufferAttachmentParameteriv";

    if (!State || !params)
        return;
    if (!Ps4FboIsFramebufferTarget(target))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, Where);
        return;
    }

    Fbo = Ps4FboGetBoundFboForTarget(State, target);
    if (!Fbo)
    {
        BOOL Color = attachment == GL_FRONT_LEFT || attachment == GL_BACK_LEFT;
        if (!Color && attachment != GL_DEPTH && attachment != GL_STENCIL &&
            attachment != GL_FRONT_RIGHT && attachment != GL_BACK_RIGHT)
            goto InvalidAttachment;
        if (attachment == GL_FRONT_RIGHT || attachment == GL_BACK_RIGHT ||
            (attachment == GL_BACK_LEFT && !State->DoubleBuffered))
            goto MissingAttachment;
        switch (pname)
        {
            case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE: *params = GL_FRAMEBUFFER_DEFAULT; return;
            case GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING:
                *params = State->CoreProfile && Color ? GL_SRGB : GL_LINEAR;
                return;
            case GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE: *params = GL_UNSIGNED_NORMALIZED; return;
            case GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE:
            case GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE:
            case GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE:
            case GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE:
                *params = Color ? 8 : 0; return;
            case GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE: *params = attachment == GL_DEPTH ? 24 : 0; return;
            case GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE: *params = attachment == GL_STENCIL ? 8 : 0; return;
            default: goto InvalidProperty;
        }
    }

    if (attachment >= GL_COLOR_ATTACHMENT0 &&
        attachment < GL_COLOR_ATTACHMENT0 + PS4OGL_FBO_MAX_COLOR_ATTACH)
        Att = &Fbo->Color[attachment - GL_COLOR_ATTACHMENT0];
    else if (attachment == GL_DEPTH_ATTACHMENT)
        Att = &Fbo->Depth;
    else if (attachment == GL_STENCIL_ATTACHMENT)
        Att = &Fbo->Stencil;
    else if (attachment == GL_DEPTH_STENCIL_ATTACHMENT)
    {
        if (Fbo->Depth.ObjectType != Fbo->Stencil.ObjectType ||
            Fbo->Depth.ObjectSlot != Fbo->Stencil.ObjectSlot)
            goto InvalidAttachment;
        Att = &Fbo->Depth;
    }
    else
        goto InvalidAttachment;

    if (Att->ObjectName == 0u)
        goto MissingAttachment;

    if (Att->ObjectType != GL_TEXTURE &&
        (pname == GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL ||
         pname == GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE ||
         pname == GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER ||
         pname == GL_FRAMEBUFFER_ATTACHMENT_LAYERED))
        goto InvalidProperty;

    S = Ps4FboResolveAttachmentStorage(State, Att);
    if (S)
        Ps4FboGetFormatChannelBits(S->InternalFormat, &R, &G, &B, &A, &D, &St);

    switch (pname)
    {
        case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE: *params = (GLint)Att->ObjectType; break;
        case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME: *params = (GLint)Att->ObjectName; break;
        case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL: *params = Att->Level; break;
        case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE:
            *params = (Att->Textarget >= GL_TEXTURE_CUBE_MAP_POSITIVE_X &&
                       Att->Textarget <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z) ? (GLint)Att->Textarget : 0;
            break;
        case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER: *params = max(0, Att->Layer); break;
        case GL_FRAMEBUFFER_ATTACHMENT_LAYERED: *params = Att->Layer < 0; break;
        case GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING:
            *params = S && Ps4OglFboIsSrgbFormat(S->InternalFormat) ? GL_SRGB : GL_LINEAR;
            break;
        case GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE:
            *params = S && (S->InternalFormat == GL_DEPTH_COMPONENT32F ||
                            Ps4OglFboFloatFormat(S->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN)
                ? GL_FLOAT : GL_UNSIGNED_NORMALIZED;
            break;
        case GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE: *params = R; break;
        case GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE: *params = G; break;
        case GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE: *params = B; break;
        case GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE: *params = A; break;
        case GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE: *params = D; break;
        case GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE: *params = St; break;
        default: goto InvalidProperty;
    }
    return;

MissingAttachment:
    if (pname == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE || pname == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME)
    {
        *params = (pname == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE) ? GL_NONE : 0;
        return;
    }
InvalidAttachment:
    State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, Where);
    return;
InvalidProperty:
    State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, Where);
}

static GLenum
Ps4FboGetBlitDsSurface(PPS4OGL_FBO_STATE State, GLuint Binding, BOOL Stencil,
                      PPS4OGL_HW_SURFACE_DESC Desc, GLint *Bits)
{
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    const PS4OGL_FBO_ATTACH *Att;
    PPS4OGL_SURFACE_STORAGE Surface;
    GLint R, G, B, A, D, S;

    *Bits = 0;
    if (Binding == 0u)
    {
        if (!State->Host.GetDefaultDepthStencil ||
            !State->Host.GetDefaultDepthStencil(State->Host.Context, Desc))
            return GL_INVALID_OPERATION;
    }
    else
    {
        Fbo = Ps4FboFindFbo(State, Binding, FALSE);
        if (!Fbo)
            return GL_INVALID_FRAMEBUFFER_OPERATION;
        Att = Stencil ? &Fbo->Stencil : &Fbo->Depth;
        if (Att->ObjectName == 0u)
            return GL_NO_ERROR;
        Surface = Ps4FboGetSingleSampleDsAttachment(State, Att);
        if (!Surface || !Surface->IsDepthStencil || !Ps4FboFillDescFromStorage(Surface, Desc))
            return GL_INVALID_OPERATION;
    }
    Ps4FboGetFormatChannelBits(Desc->InternalFormat, &R, &G, &B, &A, &D, &S);
    *Bits = Stencil ? S : D;
    if (Stencil && S > 8)
        return GL_INVALID_OPERATION;
    return GL_NO_ERROR;
}

static ULONG
Ps4FboBlitNearestSample(GLint Src0, GLint Src1, GLint Dst0, GLint Dst1, ULONG Pixel, ULONG Limit)
{
    BOOL Flip = (Src0 < Src1) != (Dst0 < Dst1);
    ULONGLONG SrcSpan = (LONGLONG)max(Src0, Src1) - min(Src0, Src1);
    ULONGLONG DstSpan = (LONGLONG)max(Dst0, Dst1) - min(Dst0, Dst1);
    ULONGLONG Offset = Flip ? (LONGLONG)max(Dst0, Dst1) - 1 - Pixel
                            : (LONGLONG)Pixel - min(Dst0, Dst1);
    ULONGLONG Product = Offset * SrcSpan;
    /* Sample at the destination pixel center without overflowing 64 bits. */
    LONGLONG Sample = (LONGLONG)min(Src0, Src1) + (LONGLONG)(Product / DstSpan) +
        (LONGLONG)((2u * (Product % DstSpan) + SrcSpan) / (2u * DstSpan));
    return Sample >= 0 && Sample < Limit ? (ULONG)Sample : ~0u;
}

static VOID
Ps4FboClipBlitAxis(GLint Src0, GLint Src1, GLint Dst0, GLint Dst1, ULONG Limit,
                   LONGLONG *Lo, LONGLONG *Hi)
{
    *Lo = max(*Lo, min(Dst0, Dst1));
    *Hi = min(*Hi, max(Dst0, Dst1));
    if (Src0 == Src1)
    {
        *Hi = *Lo;
        return;
    }
    if (min(Src0, Src1) >= 0 && (ULONG)max(Src0, Src1) <= Limit)
        return;
    while (*Lo < *Hi && Ps4FboBlitNearestSample(Src0, Src1, Dst0, Dst1, (ULONG)*Lo, Limit) == ~0u)
        ++*Lo;
    while (*Lo < *Hi && Ps4FboBlitNearestSample(Src0, Src1, Dst0, Dst1, (ULONG)(*Hi - 1), Limit) == ~0u)
        --*Hi;
}

typedef enum _PS4OGL_DS_COPY_MODE
{
    Ps4DsCopyDepth,
    Ps4DsCopyStencil,
    Ps4DsCopyClampedDepth
} PS4OGL_DS_COPY_MODE;

static GLenum
Ps4FboCopyDsPlane(PPS4OGL_FBO_STATE State, const PS4OGL_HW_SURFACE_DESC *Src,
                  const PS4OGL_HW_SURFACE_DESC *Dst, const GLint SrcRect[4],
                  const GLint DstRect[4], const LONGLONG Clip[4], PS4OGL_DS_COPY_MODE Mode)
{
    PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
    BOOL Stencil = Mode == Ps4DsCopyStencil;
    ULONG Bytes = Stencil ? 1u : sizeof(GLfloat);
    ULONGLONG SrcBase = Stencil ? Ps4OglStencilPlaneOffset(Src->PitchPixels, Src->Height) : 0;
    ULONGLONG DstBase = Stencil ? Ps4OglStencilPlaneOffset(Dst->PitchPixels, Dst->Height) : 0;
    LONGLONG X0 = max(max(0, min(DstRect[0], DstRect[2])), Clip[0]);
    LONGLONG Y0 = max(max(0, min(DstRect[1], DstRect[3])), Clip[1]);
    LONGLONG X1 = min(min((LONGLONG)Dst->Width, max(DstRect[0], DstRect[2])), Clip[2]);
    LONGLONG Y1 = min(min((LONGLONG)Dst->Height, max(DstRect[1], DstRect[3])), Clip[3]);
    ULONG SrcLo = ~0u, SrcHi = 0u, SrcStart, DstStart, SrcBytes, DstBytes;
    ULONG X, Y, SrcBand = ~0u, DstBand = ~0u;
    ULONGLONG DstOffset = 0u;
    UCHAR *SrcTiles, *DstTiles;
    ULONG *SourceX;
    GLenum Error = GL_INVALID_OPERATION;

    if (X0 >= X1 || Y0 >= Y1 || SrcRect[0] == SrcRect[2] || SrcRect[1] == SrcRect[3])
        return GL_NO_ERROR;
    if (!Kmt || !Src->BoHandle || !Dst->BoHandle ||
        !Ps4FboWaitFence(State, Src->LastFenceRing, Src->LastFence) ||
        !Ps4FboWaitFence(State, Dst->LastFenceRing, Dst->LastFence))
    {
        return GL_INVALID_OPERATION;
    }

    SourceX = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(X1 - X0) * sizeof(*SourceX));
    if (!SourceX)
        return GL_OUT_OF_MEMORY;
    for (X = (ULONG)X0; X < (ULONG)X1; ++X)
    {
        ULONG Sample = Ps4FboBlitNearestSample(SrcRect[0], SrcRect[2], DstRect[0], DstRect[2], X, Src->Width);
        SourceX[X - (ULONG)X0] = Sample;
        if (Sample != ~0u)
        {
            SrcLo = min(SrcLo, Sample);
            SrcHi = max(SrcHi, Sample);
        }
    }
    if (SrcLo == ~0u)
    {
        HeapFree(GetProcessHeap(), 0, SourceX);
        return GL_NO_ERROR;
    }

    SrcStart = SrcLo & ~7u;
    DstStart = (ULONG)X0 & ~7u;
    SrcBytes = (((SrcHi + 8u) & ~7u) - SrcStart) * 8u * Bytes;
    DstBytes = ((((ULONG)X1 + 7u) & ~7u) - DstStart) * 8u * Bytes;
    SrcTiles = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)SrcBytes + DstBytes);
    if (!SrcTiles)
    {
        HeapFree(GetProcessHeap(), 0, SourceX);
        return GL_OUT_OF_MEMORY;
    }
    DstTiles = SrcTiles + SrcBytes;

    for (Y = (ULONG)Y0; Y < (ULONG)Y1; ++Y)
    {
        ULONG Sy = Ps4FboBlitNearestSample(SrcRect[1], SrcRect[3], DstRect[1], DstRect[3], Y, Src->Height);
        ULONG Dy = Dst->IsDefaultFb ? Dst->Height - 1u - Y : Y;
        if (Sy == ~0u)
            continue;
        if (Src->IsDefaultFb)
            Sy = Src->Height - 1u - Sy;

        if ((Dy & ~7u) != DstBand)
        {
            if (DstBand != ~0u &&
                Ps4KmtBoWrite(Kmt, Dst->BoHandle, DstOffset, DstTiles, DstBytes) != 0)
                goto Done;
            DstBand = Dy & ~7u;
            DstOffset = DstBase + ((ULONGLONG)DstBand * Dst->PitchPixels + DstStart * 8u) * Bytes;
            if (Ps4KmtBoRead(Kmt, Dst->BoHandle, DstOffset, DstTiles, DstBytes) != 0)
                goto Done;
        }
        if ((Sy & ~7u) != SrcBand)
        {
            SrcBand = Sy & ~7u;
            if (Ps4KmtBoRead(Kmt, Src->BoHandle,
                            SrcBase + ((ULONGLONG)SrcBand * Src->PitchPixels + SrcStart * 8u) * Bytes,
                            SrcTiles, SrcBytes) != 0)
                goto Done;
        }
        for (X = (ULONG)X0; X < (ULONG)X1; ++X)
        {
            ULONG Sx = SourceX[X - (ULONG)X0], Si, Di;
            if (Sx == ~0u)
                continue;
            Si = ((Sx & ~7u) - SrcStart) * 8u + Ps4OglFboDepthMicrotileIndex(Sx, Sy);
            Di = ((X & ~7u) - DstStart) * 8u + Ps4OglFboDepthMicrotileIndex(X, Dy);
            if (Mode == Ps4DsCopyClampedDepth)
            {
                GLfloat Value;
                memcpy(&Value, SrcTiles + Si * Bytes, sizeof(Value));
                Value = Value > 0.0f ? min(Value, 1.0f) : 0.0f;
                memcpy(DstTiles + Di * Bytes, &Value, sizeof(Value));
            }
            else
                memcpy(DstTiles + Di * Bytes, SrcTiles + Si * Bytes, Bytes);
        }
    }
    if (DstBand == ~0u || Ps4KmtBoWrite(Kmt, Dst->BoHandle, DstOffset, DstTiles, DstBytes) == 0)
        Error = GL_NO_ERROR;
Done:
    HeapFree(GetProcessHeap(), 0, SrcTiles);
    HeapFree(GetProcessHeap(), 0, SourceX);
    return Error;
}

static void
Ps4FboGetBlitColorBounds(PPS4OGL_FBO_STATE State, ULONG Read[2], ULONG Draw[2])
{
    PS4OGL_HW_SURFACE_DESC Source, Surface;
    ULONG Width = MAXLONG, Height = MAXLONG;

    if (State->ReadFbo != 0u)
    {
        PPS4OGL_SURFACE_STORAGE Storage = Ps4FboGetFboReadStorage(State, State->ReadFbo, NULL);
        if (!Ps4FboDescribeStorage(Storage, &Source))
            return;
    }
    else if (State->DefaultReadBuffer == GL_NONE || !State->Host.GetDefaultFb ||
             !State->Host.GetDefaultFb(State->Host.Context, &Source))
        return;

    for (GLuint Slot = 0u; Slot < PS4OGL_FBO_MAX_COLOR_ATTACH; ++Slot)
    {
        if (State->DrawFbo != 0u)
        {
            if (!Ps4OglFboGetDrawSurfaceAt(State, Slot, &Surface))
                continue;
        }
        else
        {
            BOOL Main, Front;
            Ps4OglFboDefaultColorTargets(State, Slot, &Main, &Front);
            if ((!Main && !Front) || !State->Host.GetDefaultFb ||
                !State->Host.GetDefaultFb(State->Host.Context, &Surface))
                continue;
            Width = Surface.Width;
            Height = Surface.Height;
            break;
        }
        Width = min(Width, Surface.Width);
        Height = min(Height, Surface.Height);
    }
    if (Width == MAXLONG)
        return;
    Read[0] = Source.Width;
    Read[1] = Source.Height;
    Draw[0] = Width;
    Draw[1] = Height;
}

static GLenum
Ps4FboBlitDepthStencil(PPS4OGL_FBO_STATE State, const GLint SrcRect[4], const GLint DstRect[4],
                      GLbitfield Mask, LONGLONG Clip[4])
{
    PS4OGL_HW_SURFACE_DESC Src[2], Dst[2];
    BOOL Copy[2] = {FALSE, FALSE};
    ULONG Read[2] = {MAXLONG, MAXLONG}, Draw[2] = {MAXLONG, MAXLONG};
    GLint X, Y;
    GLsizei W, H;
    ULONG I;

    /* Validate both planes before writing either one or entering the color path. */
    for (I = 0u; I < 2u; ++I)
    {
        GLint SrcBits, DstBits;
        GLenum Error;
        if ((Mask & (I == 0u ? GL_DEPTH_BUFFER_BIT : GL_STENCIL_BUFFER_BIT)) == 0u)
            continue;
        Error = Ps4FboGetBlitDsSurface(State, State->ReadFbo, I != 0u, &Src[I], &SrcBits);
        if (Error != GL_NO_ERROR)
            return Error;
        if (SrcBits == 0)
            continue;
        Error = Ps4FboGetBlitDsSurface(State, State->DrawFbo, I != 0u, &Dst[I], &DstBits);
        if (Error != GL_NO_ERROR)
            return Error;
        if (DstBits == 0)
            continue;
        if (SrcBits != DstBits || (I == 0u &&
            (Src[I].InternalFormat == GL_DEPTH_COMPONENT32F || Src[I].InternalFormat == GL_DEPTH32F_STENCIL8) !=
            (Dst[I].InternalFormat == GL_DEPTH_COMPONENT32F || Dst[I].InternalFormat == GL_DEPTH32F_STENCIL8)))
            return GL_INVALID_OPERATION;
        Copy[I] = TRUE;
        Read[0] = min(Read[0], Src[I].Width);
        Read[1] = min(Read[1], Src[I].Height);
        Draw[0] = min(Draw[0], Dst[I].Width);
        Draw[1] = min(Draw[1], Dst[I].Height);
    }
    Clip[0] = Clip[1] = 0;
    Clip[2] = Clip[3] = MAXLONG;
    if (!Copy[0] && !Copy[1])
        return GL_NO_ERROR;
    if (Mask & GL_COLOR_BUFFER_BIT)
    {
        ULONG ColorRead[2] = {MAXLONG, MAXLONG}, ColorDraw[2] = {MAXLONG, MAXLONG};
        Ps4FboGetBlitColorBounds(State, ColorRead, ColorDraw);
        for (I = 0u; I < 2u; ++I)
        {
            Read[I] = min(Read[I], ColorRead[I]);
            Draw[I] = min(Draw[I], ColorDraw[I]);
        }
    }
    Clip[2] = Draw[0];
    Clip[3] = Draw[1];
    if (State->Host.GetScissor && State->Host.GetScissor(State->Host.Context, &X, &Y, &W, &H))
    {
        Clip[0] = max(Clip[0], X);
        Clip[1] = max(Clip[1], Y);
        Clip[2] = min(Clip[2], (LONGLONG)X + W);
        Clip[3] = min(Clip[3], (LONGLONG)Y + H);
    }
    Ps4FboClipBlitAxis(SrcRect[0], SrcRect[2], DstRect[0], DstRect[2], Read[0], &Clip[0], &Clip[2]);
    Ps4FboClipBlitAxis(SrcRect[1], SrcRect[3], DstRect[1], DstRect[3], Read[1], &Clip[1], &Clip[3]);
    for (I = 0u; I < 2u; ++I)
    {
        if (Copy[I])
        {
            GLenum Error = Ps4FboCopyDsPlane(State, &Src[I], &Dst[I], SrcRect, DstRect, Clip,
                                              I == 0u ? Ps4DsCopyDepth : Ps4DsCopyStencil);
            if (Error != GL_NO_ERROR)
                return Error;
        }
    }
    return GL_NO_ERROR;
}

static PPS4OGL_FBO_STAGING_SLOT
Ps4FboStageFrontColor(PPS4OGL_FBO_STATE State, PPS4KMT_DEVICE Kmt,
                     PPS4OGL_HW_SURFACE_DESC Src, const ULONG *Pixels)
{
    ULONG Pitch = Ps4FboAlignPitch(Src->Width);
    ULONGLONG Bytes = (ULONGLONG)Pitch * ((Src->Height + 7ULL) & ~7ULL) * sizeof(ULONG);
    PPS4OGL_FBO_STAGING_SLOT Slot = Ps4FboAcquireStagingSlot(State, Kmt, Bytes);
    ULONG Row;

    if (!Slot)
        return NULL;
    for (Row = 0u; Row < Src->Height; ++Row)
    {
        ULONG *Dst = (ULONG *)Slot->Va + (SIZE_T)Row * Pitch;
        SIZE_T RowBytes = (SIZE_T)Src->Width * sizeof(ULONG);
        if (Pixels)
            CopyMemory(Dst, Pixels + (SIZE_T)(Src->Height - 1u - Row) * Src->Width, RowBytes);
        else
            ZeroMemory(Dst, RowBytes);
    }
    MemoryBarrier();
    Src->BoHandle = Slot->Bo.Handle;
    Src->PitchPixels = Pitch;
    return Slot;
}

static VOID
Ps4FboMarkBlitSourceUsed(PPS4OGL_FBO_STATE State, PPS4OGL_FBO_STAGING_SLOT Slot,
                        ULONGLONG Fence, ULONG Ring)
{
    if (Slot)
    {
        Slot->LastFence = Fence;
        Slot->LastFenceRing = Ring;
    }
    else
        Ps4OglFboMarkReadSurfaceUsed(State, Fence, Ring);
}

static GLenum
Ps4FboStageBlitColorChannels(PPS4OGL_FBO_STATE State, PPS4KMT_DEVICE Kmt,
                            PPS4OGL_HW_SURFACE_DESC Src, ULONG Mask, ULONG Fill,
                            PPS4OGL_FBO_STAGING_SLOT *OutSlot)
{
    PS4GPU_ESCAPE_BLT_2D Blt;
    ULONG Pitch = Ps4FboAlignPitch(Src->Width);
    ULONGLONG Bytes = (ULONGLONG)Pitch * ((Src->Height + 7ULL) & ~7ULL) * sizeof(ULONG);
    PPS4OGL_FBO_STAGING_SLOT Slot;

    if (!Kmt || Src->BoHandle == 0u)
        return GL_INVALID_OPERATION;
    Slot = Ps4FboAcquireStagingSlot(State, Kmt, Bytes);
    if (Slot == NULL)
        return GL_OUT_OF_MEMORY;

    ZeroMemory(&Blt, sizeof(Blt));
    Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
    Blt.SrcBoHandle = Src->BoHandle;
    Blt.DstBoHandle = Slot->Bo.Handle;
    Blt.SrcPitchBytes = Src->PitchPixels * sizeof(ULONG);
    Blt.DstPitchBytes = Pitch * sizeof(ULONG);
    Blt.SrcY = Src->BaseRow;
    Blt.Width = Src->Width;
    Blt.Height = Src->Height;
    Blt.BytesPerPixel = sizeof(ULONG);
    if (Ps4FboBlt2d(State, Kmt, &Blt) != 0)
        return GL_INVALID_OPERATION;
    Slot->LastFence = Blt.Fence;
    Slot->LastFenceRing = PS4GPU_RING_SDMA0;
    Ps4FboMarkBlitSourceUsed(State, NULL, Blt.Fence, PS4GPU_RING_SDMA0);
    if (!Ps4FboWaitFence(State, Slot->LastFenceRing, Slot->LastFence))
        return GL_INVALID_OPERATION;
    for (ULONG Row = 0u; Row < Src->Height; ++Row)
    {
        ULONG *Pixels = (ULONG *)Slot->Va + (SIZE_T)Row * Pitch;
        Ps4FboMaskColorRow(Pixels, Pixels, Src->Width, Mask, Fill);
    }
    MemoryBarrier();
    Src->BoHandle = Slot->Bo.Handle;
    Src->BaseRow = 0u;
    Src->PitchPixels = Pitch;
    Src->LastFence = Slot->LastFence;
    Src->LastFenceRing = Slot->LastFenceRing;
    *OutSlot = Slot;
    return GL_NO_ERROR;
}

/* Copy a scaled, flipped, or converted rectangle with the GPU. From and To hold {x0, y0, x1, y1} in
 * memory rows after BaseRow and may run backwards; Clip bounds the written area. *Fence stays zero
 * if nothing was drawn. */
static BOOL
Ps4FboDrawConvertedRect(
    PPS4OGL_FBO_STATE State, const PS4OGL_HW_SURFACE_DESC *Src, const LONGLONG From[4],
    const PS4OGL_HW_SURFACE_DESC *Dst, const LONGLONG To[4], const LONGLONG Clip[4],
    BOOL Linear, PULONGLONG Fence)
{
    PS4OGL_HW_SURFACE_DESC Image = *Src;
    PPS4OGL_FBO_STAGING_SLOT Slot = NULL;
    LONGLONG X0 = max(max(Clip[0], 0), min(To[0], To[2]));
    LONGLONG Y0 = max(max(Clip[1], 0), min(To[1], To[3]));
    LONGLONG X1 = min(min(Clip[2], (LONGLONG)Dst->Width), max(To[0], To[2]));
    LONGLONG Y1 = min(min(Clip[3], (LONGLONG)Dst->Height), max(To[1], To[3]));
    LONGLONG SrcDx = From[2] - From[0], SrcDy = From[3] - From[1];
    LONGLONG DstDx = To[2] - To[0], DstDy = To[3] - To[1];
    ULONG SrcMask, DstMask, Fill, Keep, Rect[4], I;
    GLfloat Verts[4][12];

    *Fence = 0ULL;
    if (X0 >= X1 || Y0 >= Y1)
        return TRUE;
    if (!State->Host.SubmitConvertQuad || Src->BoHandle == 0u || Dst->BoHandle == 0u)
        return FALSE;

    if (Src->BoHandle == Dst->BoHandle)
    {
        /* The areas may overlap, and one BO must not be a texture and a target in one draw. */
        const LONGLONG Full[4] = {0, 0, Src->Width, Src->Height};
        ULONGLONG Bytes = (ULONGLONG)Src->PitchPixels * ((Src->Height + 7ULL) & ~7ULL) *
                          Ps4FboTexelWords(Src->InternalFormat) * sizeof(ULONG);
        Slot = Ps4FboAcquireStagingSlot(State, Ps4FboGetKmt(State), Bytes);
        if (!Slot)
            return FALSE;
        Image.BoHandle = Slot->Bo.Handle;
        Image.BaseRow = 0u;
        if (!Ps4FboDrawConvertedRect(State, Src, Full, &Image, Full, Full, FALSE, Fence))
            return FALSE;
        Slot->LastFence = *Fence;
        Slot->LastFenceRing = PS4GPU_RING_GFX;
    }

    /* Samples hit texel centers without scaling. */
    if ((SrcDx == DstDx || SrcDx == -DstDx) && (SrcDy == DstDy || SrcDy == -DstDy))
        Linear = FALSE;
    /* Missing color reads as zero and missing alpha as one. */
    Ps4FboGetColorReadMask(Src->InternalFormat, &SrcMask, &Fill);
    Ps4FboGetColorReadMask(Dst->InternalFormat, &DstMask, &Fill);
    Keep = SrcMask & DstMask;

    Rect[0] = (ULONG)X0;
    Rect[1] = (ULONG)Y0;
    Rect[2] = (ULONG)X1;
    Rect[3] = (ULONG)Y1;
    ZeroMemory(Verts, sizeof(Verts));
    for (I = 0u; I < 4u; ++I)
    {
        /* Map the clipped corners, because far-away ones lose precision as floats. */
        double X = (double)((I & 1u) != 0u ? X1 : X0);
        double Y = (double)((I & 2u) != 0u ? Y1 : Y0);
        Verts[I][0] = (GLfloat)(2.0 * X / Dst->Width - 1.0);
        Verts[I][1] = (GLfloat)(1.0 - 2.0 * Y / Dst->Height);
        Verts[I][3] = 1.0f;
        Verts[I][4] = (GLfloat)((From[0] + (X - To[0]) * SrcDx / DstDx) / Src->Width);
        Verts[I][5] = (GLfloat)((From[1] + (Y - To[1]) * SrcDy / DstDy) / Src->Height);
        Verts[I][8] = (Keep & 0x00FF0000u) != 0u ? 1.0f : 0.0f;
        Verts[I][9] = (Keep & 0x0000FF00u) != 0u ? 1.0f : 0.0f;
        Verts[I][10] = (Keep & 0x000000FFu) != 0u ? 1.0f : 0.0f;
        Verts[I][11] = (Keep & 0xFF000000u) != 0u ? 1.0f : 0.0f;
    }
    if (!State->Host.SubmitConvertQuad(State->Host.Context, Dst, &Image, (const GLfloat (*)[12])Verts,
                                       Rect, Linear, Fence))
        return FALSE;
    if (Slot)
        Slot->LastFence = *Fence;
    return TRUE;
}

static BOOL
Ps4FboBlitColor(
    PPS4OGL_FBO_STATE State, PS4OGL_HW_SURFACE_DESC DstDesc, GLuint DrawSlot, BOOL DrawFront, BOOL Multiple,
    ULONG DrawWidth, ULONG DrawHeight, const LONGLONG SharedClip[4],
    GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
    GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
    GLenum filter)
{
    PS4OGL_HW_SURFACE_DESC SrcDesc;
    PPS4KMT_DEVICE Kmt;
    PPS4OGL_FBO_STAGING_SLOT SrcSlot = NULL;
    PPS4OGL_SURFACE_STORAGE DstStorage = NULL;
    const ULONG *FrontPixels = NULL;
    LONGLONG sRow0, sRow1, dRow0, dRow1;
    LONGLONG sDx, dDx, sDy, dDy;
    BOOL ReadFront;
    BOOL ScissorOn = FALSE;
    BOOL DeferDropDstClear = FALSE;
    BOOL FloatColor;
    GLint ScX = 0, ScY = 0;
    GLsizei ScW = 0, ScH = 0;
    LONGLONG ClipMemX0, ClipMemY0, ClipMemX1, ClipMemY1;

    ReadFront = Ps4FboReadsFrontColor(State);
    if (ReadFront)
    {
        if (!State->Host.GetFrontColorReadback ||
            !State->Host.GetFrontColorReadback(State->Host.Context, &SrcDesc, &FrontPixels))
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBlitFramebuffer");
            return FALSE;
        }
    }
    else if (!Ps4OglFboGetReadSurface(State, &SrcDesc))
    {
        if (Multiple)
            State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBlitFramebuffer");
        return FALSE;
    }

    if (SrcDesc.Width == 0u || SrcDesc.Height == 0u || DstDesc.Width == 0u || DstDesc.Height == 0u)
        return TRUE;

    /* Map OpenGL Y endpoints into BO memory row space (top-down for DefaultFb, bottom-up for FBO) */
    sRow0 = SrcDesc.IsDefaultFb ? ((LONGLONG)SrcDesc.Height - srcY0) : srcY0;
    sRow1 = SrcDesc.IsDefaultFb ? ((LONGLONG)SrcDesc.Height - srcY1) : srcY1;
    dRow0 = DstDesc.IsDefaultFb ? ((LONGLONG)DstDesc.Height - dstY0) : dstY0;
    dRow1 = DstDesc.IsDefaultFb ? ((LONGLONG)DstDesc.Height - dstY1) : dstY1;

    sDx = (LONGLONG)srcX1 - srcX0;
    dDx = (LONGLONG)dstX1 - dstX0;
    sDy = sRow1 - sRow0;
    dDy = dRow1 - dRow0;

    /* Compute memory-space clip rect from Dst bounds and optional scissor */
    ClipMemX0 = 0;
    ClipMemY0 = 0;
    ClipMemX1 = DrawWidth;
    ClipMemY1 = DrawHeight;

    if (SharedClip)
    {
        ClipMemX0 = max(ClipMemX0, SharedClip[0]);
        ClipMemX1 = min(ClipMemX1, SharedClip[2]);
        ClipMemY0 = max(ClipMemY0, DstDesc.IsDefaultFb ? DstDesc.Height - SharedClip[3] : SharedClip[1]);
        ClipMemY1 = min(ClipMemY1, DstDesc.IsDefaultFb ? DstDesc.Height - SharedClip[1] : SharedClip[3]);
        if (ClipMemX0 >= ClipMemX1 || ClipMemY0 >= ClipMemY1)
            return TRUE;
    }

    if (State->Host.GetScissor)
        ScissorOn = State->Host.GetScissor(State->Host.Context, &ScX, &ScY, &ScW, &ScH);

    if (ScissorOn)
    {
        LONGLONG ScMemX0, ScMemX1, ScMemY0, ScMemY1;
        if (ScW <= 0 || ScH <= 0)
            return TRUE;
        ScMemX0 = ScX;
        ScMemX1 = (LONGLONG)ScX + ScW;
        ScMemY0 = DstDesc.IsDefaultFb ? (LONGLONG)DstDesc.Height - ScY - ScH : ScY;
        ScMemY1 = DstDesc.IsDefaultFb ? (LONGLONG)DstDesc.Height - ScY : (LONGLONG)ScY + ScH;
        if (ScMemX0 > ClipMemX0) ClipMemX0 = ScMemX0;
        if (ScMemY0 > ClipMemY0) ClipMemY0 = ScMemY0;
        if (ScMemX1 < ClipMemX1) ClipMemX1 = ScMemX1;
        if (ScMemY1 < ClipMemY1) ClipMemY1 = ScMemY1;
        if (ClipMemX1 <= ClipMemX0 || ClipMemY1 <= ClipMemY0)
            return TRUE;
    }

    FloatColor = Ps4OglFboFloatFormat(DstDesc.InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN ||
                 Ps4OglFboFloatFormat(SrcDesc.InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN;
    if (State->CoreProfile || FloatColor)
    {
        LONGLONG Y0 = DstDesc.IsDefaultFb ? DstDesc.Height - ClipMemY1 : ClipMemY0;
        LONGLONG Y1 = DstDesc.IsDefaultFb ? DstDesc.Height - ClipMemY0 : ClipMemY1;
        Ps4FboClipBlitAxis(srcX0, srcX1, dstX0, dstX1, SrcDesc.Width, &ClipMemX0, &ClipMemX1);
        Ps4FboClipBlitAxis(srcY0, srcY1, dstY0, dstY1, SrcDesc.Height, &Y0, &Y1);
        if (ClipMemX0 >= ClipMemX1 || Y0 >= Y1)
            return TRUE;
        ClipMemY0 = DstDesc.IsDefaultFb ? DstDesc.Height - Y1 : Y0;
        ClipMemY1 = DstDesc.IsDefaultFb ? DstDesc.Height - Y0 : Y1;
    }

    if (State->DrawFbo != 0u)
    {
        DstStorage = Ps4FboGetFboDrawStorage(State, State->DrawFbo, DrawSlot, NULL);
        if (DstStorage && DstStorage->PendingClear)
        {
            LONG DstMinX = (dstX0 < dstX1) ? (LONG)dstX0 : (LONG)dstX1;
            LONG DstMaxX = (dstX0 > dstX1) ? (LONG)dstX0 : (LONG)dstX1;
            LONG DstMinY = (dstY0 < dstY1) ? (LONG)dstY0 : (LONG)dstY1;
            LONG DstMaxY = (dstY0 > dstY1) ? (LONG)dstY0 : (LONG)dstY1;
            LONG SrcMinX = (srcX0 < srcX1) ? (LONG)srcX0 : (LONG)srcX1;
            LONG SrcMaxX = (srcX0 > srcX1) ? (LONG)srcX0 : (LONG)srcX1;
            LONG SrcMinY = (srcY0 < srcY1) ? (LONG)srcY0 : (LONG)srcY1;
            LONG SrcMaxY = (srcY0 > srcY1) ? (LONG)srcY0 : (LONG)srcY1;
            BOOL FullOverwrite =
                !ScissorOn &&
                DstMinX <= 0 && DstMinY <= 0 &&
                ClipMemX0 == 0 && ClipMemY0 == 0 &&
                ClipMemX1 == DstDesc.Width && ClipMemY1 == DstDesc.Height &&
                DstStorage->Depth == 1u && DstDesc.BaseRow == 0u &&
                DstMaxX >= (LONG)DstStorage->Width && DstMaxY >= (LONG)DstStorage->Height &&
                SrcMinX >= 0 && SrcMinY >= 0 &&
                SrcMaxX <= (LONG)SrcDesc.Width && SrcMaxY <= (LONG)SrcDesc.Height;
            if (FullOverwrite)
            {
                DeferDropDstClear = TRUE;
            }
            else
            {
                Ps4FboFlushPendingClear(State, DstStorage);
                DstDesc.LastFence = DstStorage->LastFence;
                DstDesc.LastFenceRing = DstStorage->LastFenceRing;
            }
        }
    }

    Kmt = Ps4FboGetKmt(State);
    if (ReadFront && SrcDesc.BoHandle == 0u)
    {
        SrcSlot = Ps4FboStageFrontColor(State, Kmt, &SrcDesc, FrontPixels);
        if (SrcSlot == NULL)
        {
            State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glBlitFramebuffer");
            return FALSE;
        }
    }
    if (State->CoreProfile && !SrcDesc.IsDefaultFb && !FloatColor)
    {
        ULONG SrcMask, SrcFill, DstMask, DstFill;
        Ps4FboGetColorReadMask(SrcDesc.InternalFormat, &SrcMask, &SrcFill);
        Ps4FboGetColorReadMask(DstDesc.InternalFormat, &DstMask, &DstFill);
        if ((DstMask & ~SrcMask) != 0u)
        {
            GLenum Error = Ps4FboStageBlitColorChannels(State, Kmt, &SrcDesc, SrcMask, SrcFill, &SrcSlot);
            if (Error != GL_NO_ERROR)
            {
                State->Host.SetError(State->Host.Context, Error, "glBlitFramebuffer format conversion");
                return FALSE;
            }
        }
    }

    /*
     * Fast path 1: 1:1 non-flipped copy in memory row space -> single sDMA0 COPY_2D!
     * Crucially handles WineD3D swapchain_blit: FBO (0,H)-(W,0) -> DefaultFb (0,0)-(W,H),
     * where sDy == dDy == -H (both reversed identically -> zero flip in memory!).
     * KMD orders GFX7->sDMA0 on GPU via POLL_REG_MEM.
     */
    if (Kmt && SrcDesc.BoHandle != 0u && DstDesc.BoHandle != 0u &&
        (SrcDesc.BoHandle != DstDesc.BoHandle || SrcDesc.BaseRow != DstDesc.BaseRow) &&
        sDx == dDx && sDy == dDy && sDx != 0 && sDy != 0)
    {
        LONGLONG sx = min(srcX0, srcX1);
        LONGLONG sy = min(sRow0, sRow1);
        LONGLONG dx = min(dstX0, dstX1);
        LONGLONG dy = min(dRow0, dRow1);
        LONGLONG w  = (sDx > 0) ? sDx : -sDx;
        LONGLONG h  = (sDy > 0) ? sDy : -sDy;

        /* Symmetrically clip to Dst clip rect (bounds + scissor) */
        if (dx < ClipMemX0) { LONGLONG d = ClipMemX0 - dx; dx += d; sx += d; w -= d; }
        if (dy < ClipMemY0) { LONGLONG d = ClipMemY0 - dy; dy += d; sy += d; h -= d; }
        if (dx + w > ClipMemX1) { w = ClipMemX1 - dx; }
        if (dy + h > ClipMemY1) { h = ClipMemY1 - dy; }

        /* Symmetrically clip to Src bounds */
        if (sx < 0) { LONGLONG d = -sx; sx += d; dx += d; w -= d; }
        if (sy < 0) { LONGLONG d = -sy; sy += d; dy += d; h -= d; }
        if (sx + w > (LONG)SrcDesc.Width)  { w = (LONG)SrcDesc.Width - sx; }
        if (sy + h > (LONG)SrcDesc.Height) { h = (LONG)SrcDesc.Height - sy; }

        if (w <= 0 || h <= 0)
            return TRUE;

        if (FloatColor)
        {
            ULONGLONG Fence;
            if (Ps4FboCopyFloatRect(State, &SrcDesc, (ULONG)sx, SrcDesc.BaseRow + (ULONG)sy,
                                    &DstDesc, (ULONG)dx, DstDesc.BaseRow + (ULONG)dy, (ULONG)w, (ULONG)h, &Fence))
            {
                Ps4OglFboMarkDrawSurfaceDirtyAt(State, DrawSlot, Fence, PS4GPU_RING_SDMA0);
                Ps4FboMarkBlitSourceUsed(State, SrcSlot, Fence, PS4GPU_RING_SDMA0);
                return TRUE;
            }
        }
        else
        {
            PS4GPU_ESCAPE_BLT_2D Blt;
            ZeroMemory(&Blt, sizeof(Blt));
            Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
            Blt.DstBoHandle = DstDesc.BoHandle;
            Blt.SrcBoHandle = SrcDesc.BoHandle;
            Blt.DstPitchBytes = DstDesc.PitchPixels * 4u;
            Blt.SrcPitchBytes = SrcDesc.PitchPixels * 4u;
            Blt.DstX = (ULONG)dx;
            Blt.DstY = DstDesc.BaseRow + (ULONG)dy;
            Blt.SrcX = (ULONG)sx;
            Blt.SrcY = SrcDesc.BaseRow + (ULONG)sy;
            Blt.Width = (ULONG)w;
            Blt.Height = (ULONG)h;
            Blt.BytesPerPixel = 4u;
            Blt.WaitIdle = 0u;
            if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
            {
                if (DeferDropDstClear)
                    DstStorage->PendingClear = FALSE;
                if (DstDesc.IsDefaultFb)
                    State->Host.MarkDefaultFbHwDirty(State->Host.Context, DrawFront, Blt.Fence, PS4GPU_RING_SDMA0);
                else
                    Ps4OglFboMarkDrawSurfaceDirtyAt(State, DrawSlot, Blt.Fence, PS4GPU_RING_SDMA0);
                Ps4FboMarkBlitSourceUsed(State, SrcSlot, Blt.Fence, PS4GPU_RING_SDMA0);
                return TRUE;
            }
        }
    }

    if (FloatColor)
    {
        const LONGLONG From[4] = {srcX0, sRow0, srcX1, sRow1};
        const LONGLONG To[4] = {dstX0, dRow0, dstX1, dRow1};
        const LONGLONG Clip[4] = {ClipMemX0, ClipMemY0, ClipMemX1, ClipMemY1};
        ULONGLONG Fence;

        if (!Ps4FboDrawConvertedRect(State, &SrcDesc, From, &DstDesc, To, Clip, filter == GL_LINEAR, &Fence))
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBlitFramebuffer(float)");
            return FALSE;
        }
        if (Fence == 0ULL)
            return TRUE;
        if (DeferDropDstClear)
            DstStorage->PendingClear = FALSE;
        if (DstDesc.IsDefaultFb)
            State->Host.MarkDefaultFbHwDirty(State->Host.Context, DrawFront, Fence, PS4GPU_RING_GFX);
        else
            Ps4OglFboMarkDrawSurfaceDirtyAt(State, DrawSlot, Fence, PS4GPU_RING_GFX);
        Ps4FboMarkBlitSourceUsed(State, SrcSlot, Fence, PS4GPU_RING_GFX);
        return TRUE;
    }

    /* Fast path 2: Hardware GFX7 textured quad draw (handles stretch, X/Y flip, self-blit, scissor) */
    if (SrcDesc.BoHandle != 0u && DstDesc.BoHandle != 0u && State->Host.SubmitQuadEx2)
    {
        PS4OGL_HW_SURFACE_DESC QuadSrc = SrcDesc;
        PS4OGL_HW_SURFACE_DESC QuadDst = DstDesc;
        PPS4OGL_FBO_STAGING_SLOT StageSlot = NULL;
        PPS4OGL_FBO_STAGING_SLOT DstSlot = NULL;
        BOOL UsedStaging = FALSE;
        PS4GPU_VERTEX V[6];
        float Dx0, Dx1, Dy0, Dy1, U0, U1, V0, V1;
        LONGLONG QuadX0 = dstX0, QuadX1 = dstX1, QuadY0 = dstY0, QuadY1 = dstY1;
        ULONG Flags = PS4GPU_DRAW_FLAG_TEXTURED | PS4GPU_DRAW_FLAG_SCISSOR;
        LONGLONG DstMemX0, DstMemX1, DstMemY0, DstMemY1;
        ULONG MemScX, MemScY, MemScW, MemScH;
        ULONGLONG Fence = 0ULL;

        /* Self-blit hazard avoidance: async sDMA0 copy of Src into staging ring slot;
         * KMD orders GFX7->sDMA0 via POLL_REG_MEM and sDMA0->GFX7 via WAIT_REG_MEM. */
        if (QuadSrc.BoHandle == DstDesc.BoHandle || QuadSrc.BaseRow != 0u)
        {
            ULONGLONG StagingBytes = (ULONGLONG)QuadSrc.PitchPixels * (ULONGLONG)QuadSrc.Height * 4ULL;
            StageSlot = Kmt ? Ps4FboAcquireStagingSlot(State, Kmt, StagingBytes) : NULL;
            if (StageSlot != NULL)
            {
                PS4GPU_ESCAPE_BLT_2D Blt;
                ZeroMemory(&Blt, sizeof(Blt));
                Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
                Blt.DstBoHandle = StageSlot->Bo.Handle;
                Blt.SrcBoHandle = QuadSrc.BoHandle;
                Blt.DstPitchBytes = QuadSrc.PitchPixels * 4u;
                Blt.SrcPitchBytes = QuadSrc.PitchPixels * 4u;
                Blt.SrcY = QuadSrc.BaseRow;
                Blt.Width = QuadSrc.Width;
                Blt.Height = QuadSrc.Height;
                Blt.BytesPerPixel = 4u;
                Blt.WaitIdle = 0u;
                if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
                {
                    StageSlot->LastFence = Blt.Fence;
                    StageSlot->LastFenceRing = PS4GPU_RING_SDMA0;
                    Ps4FboMarkBlitSourceUsed(State, SrcSlot, Blt.Fence, PS4GPU_RING_SDMA0);
                    QuadSrc.BoHandle = StageSlot->Bo.Handle;
                    QuadSrc.BaseRow = 0u;
                    QuadSrc.LastFence = Blt.Fence;
                    QuadSrc.LastFenceRing = PS4GPU_RING_SDMA0;
                    UsedStaging = TRUE;
                }
            }
            if (!UsedStaging)
            {
                State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBlitFramebuffer");
                return FALSE;
            }
        }

        if (!DstDesc.IsDefaultFb)
            Flags |= PS4GPU_DRAW_FLAG_Y_UP;
        if (filter == GL_NEAREST)
            Flags |= PS4GPU_DRAW_FLAG_TEX_NEAREST;

        /* Intersect dst rect in memory space with ClipMem rect */
        DstMemX0 = (dstX0 < dstX1) ? (LONG)dstX0 : (LONG)dstX1;
        DstMemX1 = (dstX0 > dstX1) ? (LONG)dstX0 : (LONG)dstX1;
        DstMemY0 = (dRow0 < dRow1) ? dRow0 : dRow1;
        DstMemY1 = (dRow0 > dRow1) ? dRow0 : dRow1;
        if (DstMemX0 < ClipMemX0) DstMemX0 = ClipMemX0;
        if (DstMemY0 < ClipMemY0) DstMemY0 = ClipMemY0;
        if (DstMemX1 > ClipMemX1) DstMemX1 = ClipMemX1;
        if (DstMemY1 > ClipMemY1) DstMemY1 = ClipMemY1;
        if (DstMemX1 <= DstMemX0 || DstMemY1 <= DstMemY0)
            return TRUE;

        MemScX = (ULONG)DstMemX0;
        MemScY = (ULONG)DstMemY0;
        MemScW = (ULONG)(DstMemX1 - DstMemX0);
        MemScH = (ULONG)(DstMemY1 - DstMemY0);

        if (DstDesc.BaseRow != 0u)
        {
            ULONGLONG StagingBytes = (ULONGLONG)DstDesc.PitchPixels * DstDesc.Height * sizeof(ULONG);
            DstSlot = Kmt ? Ps4FboAcquireStagingSlot(State, Kmt, StagingBytes) : NULL;
            if (DstSlot == NULL)
            {
                State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glBlitFramebuffer");
                return FALSE;
            }
            QuadDst.BoHandle = DstSlot->Bo.Handle;
            QuadDst.BaseRow = 0u;
        }

        if (State->CoreProfile)
        {
            LONGLONG LoY = DstDesc.IsDefaultFb ? DstDesc.Height - DstMemY1 : DstMemY0;
            LONGLONG HiY = DstDesc.IsDefaultFb ? DstDesc.Height - DstMemY0 : DstMemY1;
            double ScaleX = (double)sDx / (double)dDx;
            double ScaleY = (double)sDy / (double)((LONGLONG)dstY1 - dstY0);

            /* Rebase the texture mapping before narrowing far-away vertices to float. */
            QuadX0 = dstX0 < dstX1 ? DstMemX0 : DstMemX1;
            QuadX1 = dstX0 < dstX1 ? DstMemX1 : DstMemX0;
            QuadY0 = dstY0 < dstY1 ? LoY : HiY;
            QuadY1 = dstY0 < dstY1 ? HiY : LoY;
            U0 = (float)((srcX0 + (double)(QuadX0 - dstX0) * ScaleX) / QuadSrc.Width);
            U1 = (float)((srcX0 + (double)(QuadX1 - dstX0) * ScaleX) / QuadSrc.Width);
            V0 = (float)(((double)sRow0 + (double)(QuadY0 - dstY0) * ScaleY) / QuadSrc.Height);
            V1 = (float)(((double)sRow0 + (double)(QuadY1 - dstY0) * ScaleY) / QuadSrc.Height);
        }
        else
        {
            U0 = (float)srcX0 / (float)QuadSrc.Width;
            U1 = (float)srcX1 / (float)QuadSrc.Width;
            V0 = (float)sRow0 / (float)QuadSrc.Height;
            V1 = (float)sRow1 / (float)QuadSrc.Height;
        }
        Dx0 = (2.0f * (float)QuadX0 / (float)DstDesc.Width) - 1.0f;
        Dx1 = (2.0f * (float)QuadX1 / (float)DstDesc.Width) - 1.0f;
        Dy0 = (2.0f * (float)QuadY0 / (float)DstDesc.Height) - 1.0f;
        Dy1 = (2.0f * (float)QuadY1 / (float)DstDesc.Height) - 1.0f;

        ZeroMemory(V, sizeof(V));
        V[0].X = Dx0; V[0].Y = Dy0; V[0].W = 1.0f; V[0].R = V[0].G = V[0].B = V[0].A = 1.0f; V[0].U = U0; V[0].V = V0;
        V[1].X = Dx1; V[1].Y = Dy0; V[1].W = 1.0f; V[1].R = V[1].G = V[1].B = V[1].A = 1.0f; V[1].U = U1; V[1].V = V0;
        V[2].X = Dx1; V[2].Y = Dy1; V[2].W = 1.0f; V[2].R = V[2].G = V[2].B = V[2].A = 1.0f; V[2].U = U1; V[2].V = V1;
        V[3] = V[0];
        V[4] = V[2];
        V[5].X = Dx0; V[5].Y = Dy1; V[5].W = 1.0f; V[5].R = V[5].G = V[5].B = V[5].A = 1.0f; V[5].U = U0; V[5].V = V1;

        if (State->Host.SubmitQuadEx2(State->Host.Context, &QuadDst, &QuadSrc, V, 6u, Flags,
                                      MemScX, MemScY, MemScW, MemScH, &Fence))
        {
            if (UsedStaging)
            {
                if (StageSlot != NULL && Fence != 0ULL)
                {
                    StageSlot->LastFence = Fence;
                    StageSlot->LastFenceRing = PS4GPU_RING_GFX;
                }
            }
            else
            {
                Ps4FboMarkBlitSourceUsed(State, SrcSlot, Fence, PS4GPU_RING_GFX);
            }
            if (DstSlot != NULL)
            {
                PS4GPU_ESCAPE_BLT_2D Blt;
                DstSlot->LastFence = Fence;
                DstSlot->LastFenceRing = PS4GPU_RING_GFX;

                /* The quad covers the scissor; copy only that region into the slice. */
                ZeroMemory(&Blt, sizeof(Blt));
                Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
                Blt.DstBoHandle = DstDesc.BoHandle;
                Blt.SrcBoHandle = DstSlot->Bo.Handle;
                Blt.DstPitchBytes = Blt.SrcPitchBytes = DstDesc.PitchPixels * sizeof(ULONG);
                Blt.DstX = Blt.SrcX = MemScX;
                Blt.SrcY = MemScY;
                Blt.DstY = DstDesc.BaseRow + MemScY;
                Blt.Width = MemScW;
                Blt.Height = MemScH;
                Blt.BytesPerPixel = sizeof(ULONG);
                if (Ps4FboBlt2d(State, Kmt, &Blt) != 0)
                {
                    State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBlitFramebuffer");
                    return FALSE;
                }
                DstSlot->LastFence = Blt.Fence;
                DstSlot->LastFenceRing = PS4GPU_RING_SDMA0;
                Ps4OglFboMarkDrawSurfaceDirtyAt(State, DrawSlot, Blt.Fence, PS4GPU_RING_SDMA0);
            }
            else
            {
                if (DeferDropDstClear)
                    DstStorage->PendingClear = FALSE;
                if (DstDesc.IsDefaultFb)
                    State->Host.MarkDefaultFbHwDirty(State->Host.Context, DrawFront, Fence, PS4GPU_RING_GFX);
                else
                    Ps4OglFboMarkDrawSurfaceDirtyAt(State, DrawSlot, Fence, PS4GPU_RING_GFX);
            }
            return TRUE;
        }
    }
    if (ReadFront || DrawFront || Multiple || DstDesc.BaseRow != 0u || SrcDesc.BaseRow != 0u)
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBlitFramebuffer");
    return FALSE;
}

static VOID
Ps4FboBlitNamedColor(PPS4OGL_FBO_STATE State,
                     GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
                     GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLenum filter,
                     const LONGLONG SharedClip[4])
{
    PS4OGL_HW_SURFACE_DESC Targets[PS4OGL_FBO_MAX_COLOR_ATTACH];
    GLuint Slots[PS4OGL_FBO_MAX_COLOR_ATTACH];
    GLuint Count = 0u;
    ULONG Width = 0u, Height = 0u;
    ULONG SourceRow = 0u;
    PPS4OGL_SURFACE_STORAGE Source = State->ReadFbo != 0u
        ? Ps4FboGetFboReadStorage(State, State->ReadFbo, &SourceRow) : NULL;

    if (State->ReadFbo != 0u && !Source)
        return;
    for (GLuint Slot = 0u; Slot < PS4OGL_FBO_MAX_COLOR_ATTACH; ++Slot)
    {
        PS4OGL_HW_SURFACE_DESC Target;
        GLuint Previous;
        if (!Ps4OglFboGetDrawSurfaceAt(State, Slot, &Target))
            continue;
        if (Target.BoHandle == 0u)
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBlitFramebuffer");
            return;
        }
        Width = Count != 0u ? min(Width, Target.Width) : Target.Width;
        Height = Count != 0u ? min(Height, Target.Height) : Target.Height;
        for (Previous = 0u; Previous < Count; ++Previous)
            if (Targets[Previous].BoHandle == Target.BoHandle && Targets[Previous].BaseRow == Target.BaseRow)
                break;
        if (Previous == Count)
        {
            Targets[Count] = Target;
            Slots[Count++] = Slot;
        }
    }
    for (GLuint Pass = 0u; Pass < 2u; ++Pass)
        for (GLuint I = 0u; I < Count; ++I)
        {
            BOOL Aliases = Source && Targets[I].BoHandle == Source->BoHandle && Targets[I].BaseRow == SourceRow;
            if (Aliases == (Pass != 0u) &&
                !Ps4FboBlitColor(State, Targets[I], Slots[I], FALSE, Count > 1u, Width, Height, SharedClip,
                                 srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, filter))
                return;
        }
}

static void APIENTRY
Ps4Fbo_glBlitFramebuffer(
    GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1,
    GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
    GLbitfield mask, GLenum filter)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PS4OGL_HW_SURFACE_DESC Dst, Front;
    GLbitfield DsMask = mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    BOOL MainTarget = FALSE, FrontTarget = FALSE, Both, FrontFirst;
    LONGLONG Clip[4];
    const LONGLONG *SharedClip = NULL;

    if (!State)
        return;
    if (filter != GL_NEAREST && filter != GL_LINEAR)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glBlitFramebuffer");
        return;
    }
    if ((mask & ~(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) != 0u)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glBlitFramebuffer");
        return;
    }
    if (DsMask && filter != GL_NEAREST)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBlitFramebuffer");
        return;
    }
    if (Ps4OglFboCheckFramebufferStatus(State, GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
        Ps4OglFboCheckFramebufferStatus(State, GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_FRAMEBUFFER_OPERATION, "glBlitFramebuffer");
        return;
    }
    if (mask == 0u)
        return;
    if ((State->ReadFbo == 0u || State->DrawFbo == 0u) && State->Host.FlushDefaultFb)
        State->Host.FlushDefaultFb(State->Host.Context, FALSE);

    if (DsMask && State->CoreProfile)
    {
        const GLint SrcRect[4] = {srcX0, srcY0, srcX1, srcY1};
        const GLint DstRect[4] = {dstX0, dstY0, dstX1, dstY1};
        GLenum Error = Ps4FboBlitDepthStencil(State, SrcRect, DstRect, mask, Clip);
        if (Error != GL_NO_ERROR)
        {
            State->Host.SetError(State->Host.Context, Error, "glBlitFramebuffer(depth/stencil)");
            return;
        }
        SharedClip = Clip;
    }
    if (!(mask & GL_COLOR_BUFFER_BIT) ||
        (State->CoreProfile &&
         (State->ReadFbo == 0u ? State->DefaultReadBuffer == GL_NONE :
          Ps4FboGetFboReadStorage(State, State->ReadFbo, NULL) == NULL)) ||
        srcX0 == srcX1 || srcY0 == srcY1 || dstX0 == dstX1 || dstY0 == dstY1)
        return;

    if (State->CoreProfile && State->DrawFbo != 0u)
    {
        Ps4FboBlitNamedColor(State, srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, filter, SharedClip);
        return;
    }

    if (State->DrawFbo == 0u && State->CoreProfile)
    {
        for (GLint Slot = 0; Slot < PS4OGL_FBO_MAX_COLOR_ATTACH; ++Slot)
        {
            BOOL Main, FrontColor;
            Ps4OglFboDefaultColorTargets(State, Slot, &Main, &FrontColor);
            MainTarget |= Main;
            FrontTarget |= FrontColor;
        }
        if (!MainTarget && !FrontTarget)
            return;
        if ((MainTarget && (!State->Host.GetDefaultFb ||
                            !State->Host.GetDefaultFb(State->Host.Context, &Dst) || Dst.BoHandle == 0u)) ||
            (FrontTarget && (!State->Host.GetFrontDrawFb ||
                             !State->Host.GetFrontDrawFb(State->Host.Context, &Front) || Front.BoHandle == 0u)))
        {
            State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glBlitFramebuffer");
            return;
        }
    }
    else if (!Ps4OglFboGetDrawSurface(State, &Dst))
        return;
    else
        MainTarget = TRUE;

    Both = MainTarget && FrontTarget;
    FrontFirst = FrontTarget && (!MainTarget || (State->ReadFbo == 0u && !Ps4FboReadsFrontColor(State)));

    /* If the read image is also a destination, overwrite it last. */
    {
        const PS4OGL_HW_SURFACE_DESC *First = FrontFirst ? &Front : &Dst;
        const PS4OGL_HW_SURFACE_DESC *Second = FrontFirst ? &Dst : &Front;
        if (Ps4FboBlitColor(State, *First, 0u, FrontFirst, Both, First->Width, First->Height, SharedClip,
                            srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, filter) && Both)
            Ps4FboBlitColor(State, *Second, 0u, !FrontFirst, TRUE, Second->Width, Second->Height, SharedClip,
                            srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, filter);
    }
}

static BOOL
Ps4FboReduceMipLevel(PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE Src,
                     PPS4OGL_SURFACE_STORAGE Dst, ULONG *Rows, ULONG *Output)
{
    ULONG X, Y, Z, Dz, Dy, Dx, C;
    BOOL ReduceDepth = Src->Depth != Dst->Depth;
    BOOL HasAlpha = Ps4FboHasAlphaChannel(Src->InternalFormat);
    BOOL Srgb = Ps4OglFboIsSrgbFormat(Src->InternalFormat);
    double SrgbToLinear[256];

    if (Srgb)
        for (C = 0u; C < ARRAYSIZE(SrgbToLinear); ++C)
            SrgbToLinear[C] = Ps4FboSrgbU8ToLinear(C);

    for (Z = 0u; Z < Dst->Depth; ++Z)
    {
        ULONG SrcZ = ReduceDepth ? 2u * Z : Z;
        ULONG NZ = ReduceDepth ? (Z + 1u == Dst->Depth ? Src->Depth - SrcZ : 2u) : 1u;
        for (Y = 0u; Y < Dst->Height; ++Y)
        {
            ULONG SrcY = 2u * Y;
            ULONG NY = (Y + 1u == Dst->Height) ? Src->Height - SrcY : 2u;
            for (Dz = 0u; Dz < NZ; ++Dz)
            {
                if (!Ps4FboReadStorageRect(State, Src, (SrcZ + Dz) * Src->Height,
                                           0u, SrcY, Src->Width, NY,
                                           Rows + Dz * NY * Src->Width, Src->Width))
                    return FALSE;
            }
            for (X = 0u; X < Dst->Width; ++X)
            {
                ULONG SrcX = 2u * X;
                ULONG NX = (X + 1u == Dst->Width) ? Src->Width - SrcX : 2u;
                ULONG Count = NX * NY * NZ;
                ULONG Sum[4] = {0u};
                double Linear[3] = {0.0};
                ULONG Pixel = 0u;
                for (Dy = 0u; Dy < NY * NZ; ++Dy)
                {
                    for (Dx = 0u; Dx < NX; ++Dx)
                    {
                        ULONG Texel = Rows[Dy * Src->Width + SrcX + Dx];
                        if (Srgb)
                        {
                            for (C = 0u; C < 3u; ++C)
                                Linear[C] += SrgbToLinear[(Texel >> (8u * C)) & 0xFFu];
                            Sum[3] += Texel >> 24;
                        }
                        else
                        {
                            for (C = 0u; C < 4u; ++C)
                                Sum[C] += (Texel >> (8u * C)) & 0xFFu;
                        }
                    }
                }
                for (C = 0u; C < 4u; ++C)
                {
                    ULONG Channel = Srgb && C < 3u ? Ps4FboLinearToSrgbU8((GLfloat)(Linear[C] / Count))
                        : (Sum[C] + Count / 2u) / Count;
                    Pixel |= Channel << (8u * C);
                }
                Output[X] = HasAlpha ? Pixel : Pixel | 0xFF000000u;
            }
            if (!Ps4FboWriteStorageRect(State, Dst, Z * Dst->Height, 0u, Y,
                                        Dst->Width, 1u, Output, Dst->Width))
                return FALSE;
        }
    }
    return TRUE;
}

static GLenum
Ps4FboGenerateMips(PPS4OGL_FBO_STATE State, PPS4OGL_TEXTURE_OBJ Tex)
{
    PS4OGL_SURFACE_STORAGE NewMips[PS4OGL_CUBE_FACES][PS4OGL_FBO_MIP_LEVELS - 1u] = {{{0}}};
    PPS4OGL_SURFACE_STORAGE Bases[PS4OGL_CUBE_FACES];
    PPS4OGL_SURFACE_STORAGE Src, Dst;
    ULONG Counts[PS4OGL_CUBE_FACES] = {0}, FaceCount, Face, I, *Rows, *Output;
    GLint Level;
    GLenum Error = GL_NO_ERROR;

    if (!Tex)
        return GL_INVALID_OPERATION;
    FaceCount = Tex->Target == GL_TEXTURE_CUBE_MAP ? PS4OGL_CUBE_FACES : 1u;
    if (FaceCount == PS4OGL_CUBE_FACES)
    {
        if (!Ps4FboGetCubeLevel(Tex, Tex->BaseLevel, Bases))
            return GL_INVALID_OPERATION;
    }
    else
        Bases[0] = Ps4FboMipStorage(Tex, Tex->BaseLevel);
    Src = Bases[0];
    if (!Src || Src->Width == 0u || Src->Height == 0u || Src->Depth == 0u)
        return GL_INVALID_OPERATION;
    if (!Ps4FboIsRgbMipFormat(Src->InternalFormat) && Src->InternalFormat != 3u && Src->InternalFormat != 4u &&
        !(State->CoreProfile && Tex->Target == GL_TEXTURE_2D && Ps4OglFboIsSrgbFormat(Src->InternalFormat)))
        return GL_INVALID_OPERATION;
    if (Tex->BaseLevel >= Tex->MaxLevel ||
        (Src->Width == 1u && Src->Height == 1u && (Tex->Target != GL_TEXTURE_3D || Src->Depth == 1u)))
        return GL_NO_ERROR;

    /* A reduction can cover three rows in each of three input slices at an odd edge. */
    Rows = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)10u * Src->Width * sizeof(*Rows));
    if (!Rows)
        return GL_OUT_OF_MEMORY;
    Output = Rows + 9u * Src->Width;

    for (Face = 0u; Face < FaceCount && Error == GL_NO_ERROR; ++Face)
    {
        Src = Bases[Face];
        for (Level = Tex->BaseLevel + 1;
             Level <= Tex->MaxLevel && Ps4FboMipLevelLimit(Tex->Target, Level) != 0u; ++Level)
        {
            ULONG W = max(1u, Src->Width / 2u);
            ULONG H = max(1u, Src->Height / 2u);
            ULONG D = Tex->Target == GL_TEXTURE_3D ? max(1u, Src->Depth / 2u) : Src->Depth;
            if (W == Src->Width && H == Src->Height && D == Src->Depth)
                break;
            Dst = &NewMips[Face][Counts[Face]++];
            if (!Ps4FboAllocStorage(State, Dst, W, H, D, Src->InternalFormat, TRUE))
            {
                Error = GL_OUT_OF_MEMORY;
                break;
            }
            if (!Ps4FboReduceMipLevel(State, Src, Dst, Rows, Output))
            {
                Error = GL_INVALID_OPERATION;
                break;
            }
            Src = Dst;
        }
    }
    if (Error == GL_NO_ERROR && !Ps4FboEnsureMips(Tex))
        Error = GL_OUT_OF_MEMORY;
    for (Face = 0u; Face < FaceCount; ++Face)
    {
        GLenum Target = FaceCount == PS4OGL_CUBE_FACES ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + Face : Tex->Target;
        for (I = 0u; I < Counts[Face]; ++I)
        {
            if (Error == GL_NO_ERROR)
            {
                Dst = Ps4FboImageMipStorage(Tex, Target, Tex->BaseLevel + I + 1u, FALSE);
                Ps4FboFreeStorage(State, Dst);
                *Dst = NewMips[Face][I];
            }
            else
                Ps4FboFreeStorage(State, &NewMips[Face][I]);
        }
    }
    HeapFree(GetProcessHeap(), 0, Rows);
    return Error;
}

static void APIENTRY
Ps4Fbo_glGenerateMipmap(GLenum target)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    GLenum Error;

    if (!State)
        return;
    if (target == GL_TEXTURE_2D || Ps4FboIsLayeredMipTexture(target) ||
        (State->CoreProfile && (target == GL_TEXTURE_1D || target == GL_TEXTURE_CUBE_MAP)))
        Error = Ps4FboGenerateMips(State, Ps4FboGetBoundTexForTarget(State, target));
    else if (target == GL_TEXTURE_1D || target == GL_TEXTURE_CUBE_MAP)
        return;
    else
        Error = GL_INVALID_ENUM;
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glGenerateMipmap");
}

static void APIENTRY
Ps4Fbo_glDrawBuffers(GLsizei n, const GLenum *bufs)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_FRAMEBUFFER_OBJ Fbo;
    ULONG Seen = 0u;

    if (!State)
        return;
    if (n < 0 || n > (GLsizei)PS4OGL_FBO_MAX_COLOR_ATTACH || (n > 0 && !bufs))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glDrawBuffers");
        return;
    }

    if (State->CoreProfile || State->DrawFbo != 0u)
    {
        for (GLsizei i = 0; i < n; ++i)
        {
            GLenum Buffer = bufs[i];
            GLenum Error;
            ULONG Bit;

            if (Buffer == GL_NONE)
                continue;
            if (State->CoreProfile)
                Error = Ps4FboValidateColorBuffer(State, State->DrawFbo, Buffer, Ps4ColorDrawBuffers);
            else
                Error = (Buffer >= GL_COLOR_ATTACHMENT0 && Buffer < GL_COLOR_ATTACHMENT0 + PS4OGL_FBO_MAX_COLOR_ATTACH)
                    ? GL_NO_ERROR : GL_INVALID_ENUM;
            if (Error != GL_NO_ERROR)
            {
                State->Host.SetError(State->Host.Context, Error, "glDrawBuffers");
                return;
            }
            Bit = 1u << (Buffer - (State->DrawFbo ? GL_COLOR_ATTACHMENT0 : GL_FRONT_LEFT));
            if ((Seen & Bit) != 0u)
            {
                State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glDrawBuffers");
                return;
            }
            Seen |= Bit;
        }
    }

    if (State->DrawFbo == 0u)
    {
        for (GLsizei i = 0; i < (GLsizei)PS4OGL_FBO_MAX_COLOR_ATTACH; ++i)
            State->DefaultDrawBuffers[i] = i < n && (State->CoreProfile || i == 0)
                ? bufs[i] : GL_NONE;
        return;
    }

    Fbo = Ps4FboFindFbo(State, State->DrawFbo, FALSE);
    if (!Fbo)
        return;
    for (GLsizei i = 0; i < (GLsizei)PS4OGL_FBO_MAX_COLOR_ATTACH; ++i)
        Fbo->DrawBuffers[i] = i < n ? bufs[i] : GL_NONE;
    Fbo->DrawBufferCount = n;
}

void APIENTRY
Ps4OglFbo_glTexImage1D(
    GLenum target, GLint level, GLint internalFormat,
    GLsizei width, GLint border, GLenum format, GLenum type, const GLvoid *pixels)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    GLenum Error = GL_NO_ERROR;

    if (!State)
        return;
    if (!State->CoreProfile)
    {
        Ps4OglFbo_glTexImage2D(target, level, internalFormat, width, 1, border, format, type, pixels);
        return;
    }

    if (target == GL_TEXTURE_1D)
        Error = Ps4FboDefineFlatMip(State, target, level, internalFormat, width, 1, border, format, type, pixels, NULL);
    else if (target == GL_PROXY_TEXTURE_1D)
    {
        ULONG Limit = Ps4FboMipLevelLimit(GL_TEXTURE_1D, level);
        if (Limit == 0u || width < 0 || border != 0)
            Error = GL_INVALID_VALUE;
        else
        {
            BOOL Fits = (ULONG)width <= Limit;
            PS4OGL_PROXY_IMAGE *P = &State->Proxy1D[level];
            P->Width = Fits ? (ULONG)width : 0u;
            P->Height = P->Depth = Fits ? 1u : 0u;
            P->InternalFormat = Fits ? (GLenum)internalFormat : 0u;
        }
    }
    else
        Error = GL_INVALID_ENUM;
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glTexImage1D");
}

void APIENTRY
Ps4OglFbo_glTexSubImage1D(
    GLenum target, GLint level, GLint xoffset, GLsizei width,
    GLenum format, GLenum type, const GLvoid *pixels)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_SURFACE_STORAGE S;
    GLenum Error;

    if (!State)
        return;
    if (!State->CoreProfile)
    {
        Ps4OglFbo_glTexSubImage2D(target, level, xoffset, 0, width, 1, format, type, pixels);
        return;
    }

    Error = target == GL_TEXTURE_1D
        ? Ps4FboFlatSubImageStorage(State, target, level, xoffset, 0, width, 1, &S)
        : GL_INVALID_ENUM;
    if (Error == GL_NO_ERROR)
        Error = Ps4FboTransferMip(State, S, TRUE, target, xoffset, 0u, 0u,
                                  width, 1u, 1u, format, type, pixels);
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glTexSubImage1D");
}

void APIENTRY
Ps4OglFbo_glCopyTexImage1D(
    GLenum target, GLint level, GLenum internalFormat, GLint x, GLint y, GLsizei width, GLint border)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    POINT Source = {x, y};
    GLenum Error;

    if (!State)
        return;
    if (!State->CoreProfile)
    {
        Ps4OglFbo_glCopyTexImage2D(target, level, internalFormat, x, y, width, 1, border);
        return;
    }

    Error = target == GL_TEXTURE_1D
        ? Ps4FboDefineFlatMip(State, target, level, internalFormat, width, 1, border,
                              GL_RGBA, GL_UNSIGNED_BYTE, NULL, &Source)
        : GL_INVALID_ENUM;
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glCopyTexImage1D");
}

void APIENTRY
Ps4OglFbo_glCopyTexSubImage1D(
    GLenum target, GLint level, GLint xoffset, GLint x, GLint y, GLsizei width)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_SURFACE_STORAGE Dst;
    GLenum Error;

    if (!State)
        return;
    if (!State->CoreProfile)
    {
        Ps4OglFbo_glCopyTexSubImage2D(target, level, xoffset, 0, x, y, width, 1);
        return;
    }

    Error = target == GL_TEXTURE_1D
        ? Ps4FboFlatSubImageStorage(State, target, level, xoffset, 0, width, 1, &Dst)
        : GL_INVALID_ENUM;
    if (Error == GL_NO_ERROR)
        Error = Ps4FboCopyImageSub(State, Dst, xoffset, 0u, 0u, x, y, width, 1u);
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glCopyTexSubImage1D");
}

static void APIENTRY
Ps4Fbo_glTexImage3D(
    GLenum target, GLint level, GLint internalFormat,
    GLsizei width, GLsizei height, GLsizei depth, GLint border,
    GLenum format, GLenum type, const GLvoid *pixels)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    PPS4OGL_SURFACE_STORAGE S;
    PS4OGL_SURFACE_STORAGE NewStorage = {0};
    ULONG Bpp, Unit;
    ULONG Limit, DepthLimit;
    GLenum ImageTarget = target;
    BOOL Proxy;
    GLenum Error;

    if (!State)
        return;
    Proxy = target == GL_PROXY_TEXTURE_3D || target == GL_PROXY_TEXTURE_2D_ARRAY;
    if (Proxy)
        ImageTarget = target == GL_PROXY_TEXTURE_3D ? GL_TEXTURE_3D : GL_TEXTURE_2D_ARRAY;
    if (!Ps4FboIsVolumeTexture(ImageTarget))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glTexImage3D");
        return;
    }
    Limit = Ps4FboMipLevelLimit(ImageTarget, level);
    if (Limit == 0u || border != 0 || width < 0 || height < 0 || depth < 0)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glTexImage3D");
        return;
    }
    DepthLimit = ImageTarget == GL_TEXTURE_3D ? Limit : PS4OGL_FBO_MAX_VOLUME_DIM;
    Error = Ps4FboVolumePixelType(format, type, &Bpp, &Unit);
    if (Error == GL_NO_ERROR && !Ps4FboIsRgbMipFormat(internalFormat))
        Error = GL_INVALID_VALUE;
    if (Error != GL_NO_ERROR)
    {
        State->Host.SetError(State->Host.Context, Error, "glTexImage3D");
        return;
    }
    if (Proxy)
    {
        BOOL Fits = (ULONG)width <= Limit && (ULONG)height <= Limit && (ULONG)depth <= DepthLimit;
        PS4OGL_PROXY_IMAGE *P = &State->ProxyVolume[target == GL_PROXY_TEXTURE_2D_ARRAY][level];
        P->Width = Fits ? (ULONG)width : 0u;
        P->Height = Fits ? (ULONG)height : 0u;
        P->Depth = Fits ? (ULONG)depth : 0u;
        P->InternalFormat = Fits ? (GLenum)internalFormat : 0u;
        return;
    }
    if ((ULONG)width > Limit || (ULONG)height > Limit || (ULONG)depth > DepthLimit)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glTexImage3D");
        return;
    }
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (Tex == NULL)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glTexImage3D");
        return;
    }
    if (Tex->Immutable && !Tex->DefiningImmutable)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glTexImage3D");
        return;
    }
    if (width == 0 || height == 0 || depth == 0)
    {
        NewStorage.Width = width;
        NewStorage.Height = height;
        NewStorage.Depth = depth;
        NewStorage.InternalFormat = internalFormat;
    }
    else if (!Ps4FboAllocStorage(State, &NewStorage, width, height, depth, internalFormat, TRUE))
        Error = GL_OUT_OF_MEMORY;
    else if (pixels != NULL || State->Host.IsPboBound(State->Host.Context, TRUE))
        Error = Ps4FboTransferMip(State, &NewStorage, TRUE, target, 0, 0, 0,
                                  width, height, depth, format, type, pixels);
    if (Error == GL_NO_ERROR && level != 0 && !Ps4FboEnsureMips(Tex))
        Error = GL_OUT_OF_MEMORY;

    if (Error != GL_NO_ERROR)
    {
        Ps4FboFreeStorage(State, &NewStorage);
        State->Host.SetError(State->Host.Context, Error, "glTexImage3D");
        return;
    }
    S = Ps4FboMipStorage(Tex, level);
    Ps4FboFreeStorage(State, S);
    *S = NewStorage;
}

static void APIENTRY
Ps4Fbo_glTexSubImage3D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset,
    GLsizei width, GLsizei height, GLsizei depth,
    GLenum format, GLenum type, const GLvoid *pixels)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_SURFACE_STORAGE S;
    GLenum Error;

    if (!State)
        return;
    if (!Ps4FboIsVolumeTexture(target))
        Error = GL_INVALID_ENUM;
    else if (Ps4FboMipLevelLimit(target, level) == 0u || xoffset < 0 || yoffset < 0 || zoffset < 0 ||
             width < 0 || height < 0 || depth < 0)
        Error = GL_INVALID_VALUE;
    else if (!(S = Ps4FboMipStorage(Ps4FboGetBoundTexForTarget(State, target), level)) ||
             S->InternalFormat == 0u)
        Error = GL_INVALID_OPERATION;
    else
    {
        if ((ULONG)xoffset + (ULONG)width > S->Width ||
            (ULONG)yoffset + (ULONG)height > S->Height ||
            (ULONG)zoffset + (ULONG)depth > S->Depth)
            Error = GL_INVALID_VALUE;
        else
            Error = Ps4FboTransferMip(State, S, TRUE, target, xoffset, yoffset, zoffset,
                                      width, height, depth, format, type, pixels);
    }
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glTexSubImage3D");
}

static GLenum
Ps4FboCopyDepthImageSub(PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE Dst,
                       ULONG DstX, ULONG DstY, GLint X, GLint Y, ULONG W, ULONG H)
{
    PS4OGL_HW_SURFACE_DESC SrcDesc, DstDesc;
    const LONGLONG NoScissor[4] = {0, 0, MAXLONG, MAXLONG};
    GLint Bits;
    GLint SrcRect[4], DstRect[4];
    LONGLONG Left, Bottom, Right, Top;
    GLenum Error;

    if (State->ReadFbo == 0u && State->Host.FlushDefaultFb)
        State->Host.FlushDefaultFb(State->Host.Context, FALSE);
    Error = Ps4FboGetBlitDsSurface(State, State->ReadFbo, FALSE, &SrcDesc, &Bits);
    if (Error != GL_NO_ERROR)
        return Error;
    if (Bits == 0)
        return GL_INVALID_OPERATION;
    if (W == 0u || H == 0u)
        return GL_NO_ERROR;
    if (!Ps4FboFillDescFromStorage(Dst, &DstDesc))
        return GL_INVALID_OPERATION;

    Left = max(0, X);
    Bottom = max(0, Y);
    Right = min((LONGLONG)X + W, SrcDesc.Width);
    Top = min((LONGLONG)Y + H, SrcDesc.Height);
    if (Left >= Right || Bottom >= Top)
        return GL_NO_ERROR;

    SrcRect[0] = (GLint)Left;
    SrcRect[1] = (GLint)Bottom;
    SrcRect[2] = (GLint)Right;
    SrcRect[3] = (GLint)Top;
    DstRect[0] = (GLint)(DstX + Left - X);
    DstRect[1] = (GLint)(DstY + Bottom - Y);
    DstRect[2] = (GLint)(DstX + Right - X);
    DstRect[3] = (GLint)(DstY + Top - Y);
    return Ps4FboCopyDsPlane(State, &SrcDesc, &DstDesc, SrcRect, DstRect, NoScissor, Ps4DsCopyClampedDepth);
}

static GLenum
Ps4FboCopyImageSub(
    PPS4OGL_FBO_STATE State, PPS4OGL_SURFACE_STORAGE Dst,
    ULONG DstX, ULONG DstY, ULONG DstZ, GLint X, GLint Y, ULONG W, ULONG H)
{
    PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
    PPS4OGL_SURFACE_STORAGE Src = NULL;
    PS4OGL_HW_SURFACE_DESC Default = {0};
    const ULONG *Drawable = NULL;
    size_t Bytes;
    ULONG SrcBaseRow = 0u, DstBaseRow = DstZ * Dst->Height;
    ULONG SrcWidth, SrcHeight, SrcX, SrcY, Row, ReadMask = ~0u, ReadFill = 0u;
    LONGLONG EndX, EndY;
    BOOL Ok;
    ULONG *Data;

    if (Ps4OglFboCheckFramebufferStatus(State, GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return GL_INVALID_FRAMEBUFFER_OPERATION;
    if (Dst->InternalFormat == GL_DEPTH_COMPONENT32F)
        return Ps4FboCopyDepthImageSub(State, Dst, DstX, DstY, X, Y, W, H);
    if (W == 0u || H == 0u)
        return GL_NO_ERROR;

    if (State->ReadFbo == 0u)
    {
        if (State->DefaultReadBuffer == GL_NONE)
            return GL_INVALID_OPERATION;
        if (Ps4FboReadsFrontColor(State))
        {
            if (!State->Host.GetFrontColorReadback ||
                !State->Host.GetFrontColorReadback(State->Host.Context, &Default, &Drawable) ||
                (Default.BoHandle != 0u && !Kmt))
                return GL_INVALID_OPERATION;
        }
        else
        {
            if (State->Host.FlushDefaultFb)
                State->Host.FlushDefaultFb(State->Host.Context, TRUE);
            if (!Kmt || !State->Host.GetDefaultFb ||
                !State->Host.GetDefaultFb(State->Host.Context, &Default) || Default.BoHandle == 0u)
                return GL_INVALID_OPERATION;
        }
        SrcWidth = Default.Width;
        SrcHeight = Default.Height;
    }
    else
    {
        Src = Ps4FboGetFboReadStorage(State, State->ReadFbo, &SrcBaseRow);
        if (!Src || Src->IsDepthStencil)
            return GL_INVALID_OPERATION;
        SrcWidth = Src->Width;
        SrcHeight = Src->Height;
    }

    SrcX = X < 0 ? 0u : (ULONG)X;
    SrcY = Y < 0 ? 0u : (ULONG)Y;
    EndX = min((LONGLONG)X + W, (LONGLONG)SrcWidth);
    EndY = min((LONGLONG)Y + H, (LONGLONG)SrcHeight);
    if (EndX <= SrcX || EndY <= SrcY)
        return GL_NO_ERROR;
    DstX += (ULONG)((LONGLONG)SrcX - X);
    DstY += (ULONG)((LONGLONG)SrcY - Y);
    W = (ULONG)EndX - SrcX;
    H = (ULONG)EndY - SrcY;

    Dst->InMipSnapshot = FALSE;
    if (Ps4OglFboFloatFormat(Dst->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN ||
        (Src != NULL && Ps4OglFboFloatFormat(Src->InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN))
    {
        PS4OGL_HW_SURFACE_DESC From = Default, To;
        PPS4OGL_FBO_STAGING_SLOT Slot = NULL;
        ULONG Ring = PS4GPU_RING_SDMA0;
        ULONGLONG Fence;

        /* The conversion writes color texels, which would corrupt depth storage. */
        if (Dst->IsDepthStencil)
            return GL_INVALID_OPERATION;
        Ps4FboFlushPendingClear(State, Src);
        Ps4FboFlushPendingClear(State, Dst);
        if ((Src != NULL && !Ps4FboFillDescFromStorage(Src, &From)) || !Ps4FboFillDescFromStorage(Dst, &To))
            return GL_INVALID_OPERATION;
        if (From.BoHandle == 0u && (Slot = Ps4FboStageFrontColor(State, Kmt, &From, Drawable)) == NULL)
            return GL_OUT_OF_MEMORY;
        if (!Ps4FboCopyFloatRect(State, &From, SrcX, SrcBaseRow + SrcY, &To, DstX, DstBaseRow + DstY, W, H, &Fence))
        {
            /* Window rows run down, so a copy from the window turns them over. */
            LONGLONG Row0 = From.IsDefaultFb ? (LONGLONG)SrcHeight - SrcY : SrcY;
            const LONGLONG SrcRect[4] = {SrcX, Row0, (LONGLONG)SrcX + W, From.IsDefaultFb ? Row0 - H : Row0 + H};
            const LONGLONG DstRect[4] = {DstX, DstY, (LONGLONG)DstX + W, (LONGLONG)DstY + H};
            From.BaseRow = SrcBaseRow;
            To.BaseRow = DstBaseRow;
            Ring = PS4GPU_RING_GFX;
            if (!Ps4FboDrawConvertedRect(State, &From, SrcRect, &To, DstRect, DstRect, FALSE, &Fence))
                return GL_INVALID_OPERATION;
        }
        if (Fence != 0ULL)
        {
            Ps4FboMarkBlitSourceUsed(State, Slot, Fence, Ring);
            Dst->LastFence = Fence;
            Dst->LastFenceRing = Ring;
        }
        return GL_NO_ERROR;
    }
    if (Src != NULL && State->CoreProfile)
        Ps4FboGetColorReadMask(Src->InternalFormat, &ReadMask, &ReadFill);
    if (!Ps4FboHasAlphaChannel(Dst->InternalFormat) ||
        (Src != NULL && !Ps4FboHasAlphaChannel(Src->InternalFormat)))
        ReadFill |= 0xFF000000u;
    if (ReadMask == ~0u && ReadFill == 0u &&
        Kmt && Src && Src->BoHandle != 0u && Dst->BoHandle != 0u &&
        (Src != Dst || SrcBaseRow != DstBaseRow))
    {
        PS4GPU_ESCAPE_BLT_2D Blt;
        Ps4FboFlushPendingClear(State, Src);
        Ps4FboFlushPendingClear(State, Dst);
        ZeroMemory(&Blt, sizeof(Blt));
        Blt.BltOp = PS4GPU_BLT_OP_COPY_2D;
        Blt.SrcBoHandle = Src->BoHandle;
        Blt.DstBoHandle = Dst->BoHandle;
        Blt.SrcPitchBytes = Src->PitchPixels * sizeof(ULONG);
        Blt.DstPitchBytes = Dst->PitchPixels * sizeof(ULONG);
        Blt.SrcX = SrcX;
        Blt.SrcY = SrcBaseRow + SrcY;
        Blt.DstX = DstX;
        Blt.DstY = DstBaseRow + DstY;
        Blt.Width = W;
        Blt.Height = H;
        Blt.BytesPerPixel = sizeof(ULONG);
        if (Ps4FboBlt2d(State, Kmt, &Blt) == 0)
        {
            Ps4OglFboMarkReadSurfaceUsed(State, Blt.Fence, PS4GPU_RING_SDMA0);
            Dst->LastFence = Blt.Fence;
            Dst->LastFenceRing = PS4GPU_RING_SDMA0;
            return GL_NO_ERROR;
        }
    }

    if (FAILED(SizeTMult(W, sizeof(*Data), &Bytes)) || FAILED(SizeTMult(Bytes, H, &Bytes)) ||
        !(Data = HeapAlloc(GetProcessHeap(), 0, Bytes)))
        return GL_OUT_OF_MEMORY;

    if (Src != NULL)
        Ok = Ps4FboReadStorageRect(State, Src, SrcBaseRow, SrcX, SrcY, W, H, Data, W);
    else if (Default.BoHandle != 0u)
    {
        Ok = Ps4FboWaitFence(State, Default.LastFenceRing, Default.LastFence);
        for (Row = 0; Ok && Row < H; ++Row)
        {
            ULONG MemY = SrcHeight - 1u - (SrcY + Row);
            ULONGLONG Off = ((ULONGLONG)MemY * Default.PitchPixels + SrcX) * sizeof(*Data);
            Ok = Ps4KmtBoRead(Kmt, Default.BoHandle, Off, Data + (SIZE_T)Row * W, W * sizeof(*Data)) == 0;
        }
    }
    else
    {
        if (Drawable != NULL)
        {
            for (Row = 0u; Row < H; ++Row)
                memcpy(Data + (SIZE_T)Row * W, Drawable + (SIZE_T)(SrcY + Row) * SrcWidth + SrcX,
                       (SIZE_T)W * sizeof(*Data));
        }
        else
        {
            ZeroMemory(Data, Bytes);
        }
        Ok = TRUE;
    }
    if (Ok && (ReadMask != ~0u || ReadFill != 0u))
        for (Row = 0u; Row < H; ++Row)
        {
            ULONG *Scanline = Data + (SIZE_T)Row * W;
            Ps4FboMaskColorRow(Scanline, Scanline, W, ReadMask, ReadFill);
        }
    if (Ok)
        Ok = Ps4FboWriteStorageRect(State, Dst, DstBaseRow, DstX, DstY, W, H, Data, W);
    HeapFree(GetProcessHeap(), 0, Data);
    return Ok ? GL_NO_ERROR : GL_INVALID_OPERATION;
}

static void APIENTRY
Ps4Fbo_glCopyTexSubImage3D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset,
    GLint x, GLint y, GLsizei width, GLsizei height)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_SURFACE_STORAGE S;
    GLenum Error;

    if (!State)
        return;
    if (!Ps4FboIsVolumeTexture(target))
        Error = GL_INVALID_ENUM;
    else if (Ps4FboMipLevelLimit(target, level) == 0u ||
             xoffset < 0 || yoffset < 0 || zoffset < 0 || width < 0 || height < 0)
        Error = GL_INVALID_VALUE;
    else if (!(S = Ps4FboMipStorage(Ps4FboGetBoundTexForTarget(State, target), level)) ||
             S->InternalFormat == 0u)
        Error = GL_INVALID_OPERATION;
    else
    {
        if ((ULONG)xoffset + (ULONG)width > S->Width ||
            (ULONG)yoffset + (ULONG)height > S->Height ||
            (ULONG)zoffset >= S->Depth)
            Error = GL_INVALID_VALUE;
        else
            Error = Ps4FboCopyImageSub(State, S, xoffset, yoffset, zoffset, x, y, width, height);
    }
    if (Error != GL_NO_ERROR)
        State->Host.SetError(State->Host.Context, Error, "glCopyTexSubImage3D");
}

static void APIENTRY
Ps4Fbo_glTexStorage2D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height);

static GLsizei
Ps4FboStorageLevelCount(GLsizei Width, GLsizei Height, GLsizei Depth);

static void APIENTRY
Ps4Fbo_glTexStorage1D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    GLsizei Level, MaxLevels;
    BOOL Ok = TRUE;
    GLenum Format = GL_RGBA, Type = GL_UNSIGNED_BYTE;

    if (State == NULL)
        return;
    if (target != GL_TEXTURE_1D)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glTexStorage1D");
        return;
    }
    MaxLevels = Ps4FboStorageLevelCount(width, 1, 1);
    if (levels < 1 || levels > MaxLevels || width < 1)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glTexStorage1D");
        return;
    }
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (Tex == NULL || Tex->Immutable)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glTexStorage1D");
        return;
    }
    if (levels > 1 && !Ps4FboEnsureMips(Tex))
    {
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glTexStorage1D");
        return;
    }
    if (Ps4FboIsDepthOrStencilFormat(internalformat))
    {
        Format = GL_DEPTH_COMPONENT;
        Type = GL_FLOAT;
    }
    Tex->DefiningImmutable = TRUE;
    for (Level = 0; Level < levels; Level++)
    {
        GLsizei W = max(1, width >> Level);
        PPS4OGL_SURFACE_STORAGE S;
        Ps4OglFbo_glTexImage1D(target, Level, (GLint)internalformat, W, 0,
                               Format, Type, NULL);
        S = Ps4FboMipStorage(Tex, Level);
        if (S == NULL || S->InternalFormat != internalformat)
        {
            Ok = FALSE;
            break;
        }
    }
    Tex->DefiningImmutable = FALSE;
    if (!Ok)
    {
        Ps4FboFreeTextureStorage(State, Tex);
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glTexStorage1D");
        return;
    }
    Tex->Immutable = TRUE;
    Tex->ImmutableLevels = levels;
    Tex->ImmutableFormat = internalformat;
    Tex->BaseLevel = 0;
    Tex->MaxLevel = levels - 1;
}

static GLsizei
Ps4FboStorageLevelCount(GLsizei Width, GLsizei Height, GLsizei Depth)
{
    GLsizei Max = 1;
    ULONG W = Width > 0 ? (ULONG)Width : 1u;
    ULONG H = Height > 0 ? (ULONG)Height : 1u;
    ULONG D = Depth > 0 ? (ULONG)Depth : 1u;
    while (W > 1u || H > 1u || D > 1u)
    {
        W = (W + 1u) >> 1;
        H = (H + 1u) >> 1;
        D = (D + 1u) >> 1;
        Max++;
    }
    return Max;
}

static void APIENTRY
Ps4Fbo_glTexStorage2D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    GLsizei Level, MaxLevels;
    GLenum Format = GL_RGBA, Type = GL_UNSIGNED_BYTE;
    BOOL Ok = TRUE;

    if (State == NULL)
        return;
    if (target != GL_TEXTURE_2D && target != GL_TEXTURE_CUBE_MAP &&
        target != GL_TEXTURE_1D_ARRAY && target != GL_TEXTURE_RECTANGLE)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glTexStorage2D");
        return;
    }
    MaxLevels = Ps4FboStorageLevelCount(width, height, 1);
    if (levels < 1 || levels > MaxLevels || width < 1 || height < 1)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glTexStorage2D");
        return;
    }
    if (target == GL_TEXTURE_RECTANGLE && levels != 1)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glTexStorage2D");
        return;
    }
    if (target == GL_TEXTURE_CUBE_MAP && width != height)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glTexStorage2D");
        return;
    }
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (Tex == NULL || Tex->Immutable)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glTexStorage2D");
        return;
    }
    if (levels > 1 && !Ps4FboEnsureMips(Tex))
    {
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glTexStorage2D");
        return;
    }
    Tex->DefiningImmutable = TRUE;
    if (Ps4FboIsDepthOrStencilFormat(internalformat))
    {
        Format = GL_DEPTH_COMPONENT;
        Type = GL_FLOAT;
    }
    for (Level = 0; Level < levels; Level++)
    {
        GLsizei W = max(1, width >> Level);
        GLsizei H = max(1, height >> Level);
        ULONG Face, FaceCount = target == GL_TEXTURE_CUBE_MAP ? PS4OGL_CUBE_FACES : 1u;
        for (Face = 0u; Face < FaceCount; Face++)
        {
            GLenum ImageTarget = target == GL_TEXTURE_CUBE_MAP
                ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + Face
                : target;
            PPS4OGL_SURFACE_STORAGE S;
            Ps4OglFbo_glTexImage2D(
                ImageTarget, Level, (GLint)internalformat, W, H, 0,
                Format, Type, NULL);
            S = Ps4FboImageMipStorage(Tex, ImageTarget, Level, FALSE);
            if (S == NULL || S->InternalFormat != internalformat)
            {
                Ok = FALSE;
                break;
            }
        }
        if (!Ok)
            break;
    }
    Tex->DefiningImmutable = FALSE;
    if (!Ok)
    {
        Ps4FboFreeTextureStorage(State, Tex);
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glTexStorage2D");
        return;
    }
    Tex->Immutable = TRUE;
    Tex->ImmutableLevels = levels;
    Tex->ImmutableFormat = internalformat;
    Tex->BaseLevel = 0;
    Tex->MaxLevel = levels - 1;
}

static void APIENTRY
Ps4Fbo_glTexStorage3D(GLenum target, GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PPS4OGL_TEXTURE_OBJ Tex;
    GLsizei Level, MaxLevels;
    BOOL Ok = TRUE;
    GLenum Format = GL_RGBA, Type = GL_UNSIGNED_BYTE;

    if (State == NULL)
        return;
    if (target != GL_TEXTURE_2D_ARRAY && target != GL_TEXTURE_3D)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glTexStorage3D");
        return;
    }
    MaxLevels = Ps4FboStorageLevelCount(width, height,
                                        target == GL_TEXTURE_3D ? depth : 1);
    if (levels < 1 || levels > MaxLevels || width < 1 || height < 1 || depth < 1)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, "glTexStorage3D");
        return;
    }
    Tex = Ps4FboGetBoundTexForTarget(State, target);
    if (Tex == NULL || Tex->Immutable)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glTexStorage3D");
        return;
    }
    if (levels > 1 && !Ps4FboEnsureMips(Tex))
    {
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glTexStorage3D");
        return;
    }
    if (Ps4FboIsDepthOrStencilFormat(internalformat))
    {
        Format = GL_DEPTH_COMPONENT;
        Type = GL_FLOAT;
    }
    Tex->DefiningImmutable = TRUE;
    for (Level = 0; Level < levels; Level++)
    {
        GLsizei W = max(1, width >> Level);
        GLsizei H = max(1, height >> Level);
        GLsizei D = target == GL_TEXTURE_2D_ARRAY ? depth : max(1, depth >> Level);
        PPS4OGL_SURFACE_STORAGE S;
        Ps4Fbo_glTexImage3D(target, Level, (GLint)internalformat, W, H, D, 0,
                            Format, Type, NULL);
        S = Ps4FboMipStorage(Tex, Level);
        if (S == NULL || S->InternalFormat != internalformat)
        {
            Ok = FALSE;
            break;
        }
    }
    Tex->DefiningImmutable = FALSE;
    if (!Ok)
    {
        Ps4FboFreeTextureStorage(State, Tex);
        State->Host.SetError(State->Host.Context, GL_OUT_OF_MEMORY, "glTexStorage3D");
        return;
    }
    Tex->Immutable = TRUE;
    Tex->ImmutableLevels = levels;
    Tex->ImmutableFormat = internalformat;
    Tex->BaseLevel = 0;
    Tex->MaxLevel = levels - 1;
}

static void
Ps4FboDefineMultisampleImage(
    GLenum Target, GLenum RealTarget, GLenum ProxyTarget, GLsizei Samples,
    GLsizei Width, GLsizei Height, GLsizei Depth, LPCSTR Where)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    GLenum Error;

    if (!State)
        return;
    if (Target != RealTarget && Target != ProxyTarget)
        Error = GL_INVALID_ENUM;
    else if (Samples <= 0 || Width < 0 || Height < 0 || Depth < 0)
        Error = GL_INVALID_VALUE;
    else if (Target == ProxyTarget)
        return; /* No request fits: all proxy dimensions and component sizes remain zero. */
    else
        Error = GL_INVALID_VALUE; /* Every positive count exceeds GL_MAX_SAMPLES. */
    State->Host.SetError(State->Host.Context, Error, Where);
}

static void APIENTRY
Ps4Fbo_glTexImage2DMultisample(
    GLenum target, GLsizei samples, GLenum internalformat,
    GLsizei width, GLsizei height, GLboolean fixedsamplelocations)
{
    (void)internalformat;
    (void)fixedsamplelocations;
    Ps4FboDefineMultisampleImage(target, GL_TEXTURE_2D_MULTISAMPLE, GL_PROXY_TEXTURE_2D_MULTISAMPLE,
                                samples, width, height, 1, "glTexImage2DMultisample");
}

static void APIENTRY
Ps4Fbo_glTexImage3DMultisample(
    GLenum target, GLsizei samples, GLenum internalformat,
    GLsizei width, GLsizei height, GLsizei depth, GLboolean fixedsamplelocations)
{
    (void)internalformat;
    (void)fixedsamplelocations;
    Ps4FboDefineMultisampleImage(target, GL_TEXTURE_2D_MULTISAMPLE_ARRAY, GL_PROXY_TEXTURE_2D_MULTISAMPLE_ARRAY,
                                samples, width, height, depth, "glTexImage3DMultisample");
}

static void APIENTRY
Ps4Fbo_glCompressedTexImage2D(
    GLenum target, GLint level, GLenum internalformat,
    GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid *data)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    UNREFERENCED_PARAMETER(border);
    UNREFERENCED_PARAMETER(imageSize);
    UNREFERENCED_PARAMETER(data);
    UNREFERENCED_PARAMETER(target);
    UNREFERENCED_PARAMETER(level);
    UNREFERENCED_PARAMETER(internalformat);
    UNREFERENCED_PARAMETER(width);
    UNREFERENCED_PARAMETER(height);
    if (State != NULL)
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM,
                             "glCompressedTexImage2D");
}

static void APIENTRY
Ps4Fbo_glCompressedTexSubImage2D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset,
    GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid *data)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    UNREFERENCED_PARAMETER(target); UNREFERENCED_PARAMETER(level);
    UNREFERENCED_PARAMETER(xoffset); UNREFERENCED_PARAMETER(yoffset);
    UNREFERENCED_PARAMETER(width); UNREFERENCED_PARAMETER(height);
    UNREFERENCED_PARAMETER(format); UNREFERENCED_PARAMETER(imageSize);
    UNREFERENCED_PARAMETER(data);
    if (State != NULL)
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM,
                             "glCompressedTexSubImage2D");
}

static void APIENTRY
Ps4Fbo_glCompressedTexImage3D(
    GLenum target, GLint level, GLenum internalformat,
    GLsizei width, GLsizei height, GLsizei depth, GLint border,
    GLsizei imageSize, const GLvoid *data)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    UNREFERENCED_PARAMETER(target); UNREFERENCED_PARAMETER(level);
    UNREFERENCED_PARAMETER(internalformat); UNREFERENCED_PARAMETER(border);
    UNREFERENCED_PARAMETER(width); UNREFERENCED_PARAMETER(height);
    UNREFERENCED_PARAMETER(depth); UNREFERENCED_PARAMETER(imageSize);
    UNREFERENCED_PARAMETER(data);
    if (State != NULL)
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM,
                             "glCompressedTexImage3D");
}

static void APIENTRY
Ps4Fbo_glCompressedTexSubImage3D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset,
    GLsizei width, GLsizei height, GLsizei depth,
    GLenum format, GLsizei imageSize, const GLvoid *data)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    UNREFERENCED_PARAMETER(target); UNREFERENCED_PARAMETER(level);
    UNREFERENCED_PARAMETER(xoffset); UNREFERENCED_PARAMETER(yoffset);
    UNREFERENCED_PARAMETER(zoffset); UNREFERENCED_PARAMETER(width);
    UNREFERENCED_PARAMETER(height); UNREFERENCED_PARAMETER(depth);
    UNREFERENCED_PARAMETER(format); UNREFERENCED_PARAMETER(imageSize);
    UNREFERENCED_PARAMETER(data);
    if (State != NULL)
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM,
                             "glCompressedTexSubImage3D");
}

static void APIENTRY
Ps4Fbo_glGetCompressedTexImage(GLenum target, GLint level, GLvoid *img)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    UNREFERENCED_PARAMETER(target); UNREFERENCED_PARAMETER(level);
    UNREFERENCED_PARAMETER(img);
    if (State != NULL)
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION,
                             "glGetCompressedTexImage");
}

static void APIENTRY
Ps4Fbo_glTexBuffer(GLenum target, GLenum internalformat, GLuint buffer)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    PS4OGL_BUFFER_TEXTURE *Texture;
    struct _PS4OGL_GL3_BUFFER *Buffer, *Old;
    ULONG i;

    if (!State)
        return;
    for (i = 0u; i < ARRAYSIZE(Ps4FboBufferFormats); ++i)
        if (Ps4FboBufferFormats[i].InternalFormat == internalformat)
            break;
    if (target != GL_TEXTURE_BUFFER || i == ARRAYSIZE(Ps4FboBufferFormats))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, "glTexBuffer");
        return;
    }
    if (!Ps4OglGl3AcquireTextureBuffer(buffer, &Buffer))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glTexBuffer");
        return;
    }

    EnterCriticalSection(&State->Share->ObjectsLock);
    Texture = Ps4FboBufferTexture(State, State->ActiveTexUnit);
    Old = Texture->Buffer;
    Texture->Buffer = Buffer;
    Texture->Format = Buffer ? &Ps4FboBufferFormats[i] : NULL;
    LeaveCriticalSection(&State->Share->ObjectsLock);
    Ps4OglGl3ReleaseTextureBuffer(Old);
}

static BOOL
Ps4FboValidateClearBuffer(PPS4OGL_FBO_STATE State, GLenum Buffer, GLint DrawBuffer,
                          BOOL ColorAllowed, GLenum OtherBuffer, const char *Where)
{
    BOOL Color = ColorAllowed && Buffer == GL_COLOR;

    if (!Color && (OtherBuffer == GL_NONE || Buffer != OtherBuffer))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_ENUM, Where);
        return FALSE;
    }
    if (DrawBuffer < 0 || DrawBuffer >= (Color ? (GLint)PS4OGL_FBO_MAX_COLOR_ATTACH : 1))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_VALUE, Where);
        return FALSE;
    }
    return TRUE;
}

static BOOL
Ps4FboCanClearBuffer(PPS4OGL_FBO_STATE State, const char *Where)
{
    if (Ps4OglFboCheckFramebufferStatus(State, GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_FRAMEBUFFER_OPERATION, Where);
        return FALSE;
    }

    return !Ps4OglIsRasterizerDiscardEnabled() &&
           !Ps4OglGl3SkipConditionalDraw(Ps4OglGetCurrentGl3InputState());
}

static BOOL
Ps4FboClearDefaultColorTarget(PPS4OGL_FBO_STATE State, PPS4KMT_DEVICE Kmt,
                             const PS4OGL_HW_SURFACE_DESC *Desc, BOOL Front,
                             ULONG Argb, const GLfloat Linear[4], ULONG Mask)
{
    GLint ScX, ScY;
    GLsizei ScW, ScH;
    BOOL Scissor;
    ULONG X = 0u, Y = 0u, W = Desc->Width, H = Desc->Height;
    LONG Status;
    ULONGLONG Fence;

    if (!Ps4FboSatisfyServerSync(State))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, "glClear sync");
        return FALSE;
    }

    Scissor = State->Host.GetScissor &&
        State->Host.GetScissor(State->Host.Context, &ScX, &ScY, &ScW, &ScH);
    if (Scissor)
    {
        LONGLONG X0 = max(ScX, 0);
        LONGLONG Y0 = max(ScY, 0);
        LONGLONG X1 = min((LONGLONG)ScX + ScW, Desc->Width);
        LONGLONG Y1 = min((LONGLONG)ScY + ScH, Desc->Height);
        if (X0 >= X1 || Y0 >= Y1)
            return TRUE;
        X = (ULONG)X0;
        Y = Desc->Height - (ULONG)Y1;
        W = (ULONG)(X1 - X0);
        H = (ULONG)(Y1 - Y0);
    }
    if (Ps4OglFboIsSrgbFormat(Desc->InternalFormat) && Ps4OglIsFramebufferSrgbEnabled())
        Argb = Ps4OglFboEncodeClearSrgb(Argb, Linear);

    if (!Scissor && Mask == 0xFu)
    {
        PS4GPU_ESCAPE_GFX3D_CLEAR Clr;
        ZeroMemory(&Clr, sizeof(Clr));
        Clr.TargetBoHandle = Desc->BoHandle;
        Clr.Width = Desc->Width;
        Clr.Height = Desc->Height;
        Clr.PitchPixels = Desc->PitchPixels;
        Clr.ArgbColor = Argb;
        Status = Ps4KmtGfx3dClear(Kmt, &Clr);
        Fence = Clr.Fence;
    }
    else
    {
        PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2 Req;
        ZeroMemory(&Req, sizeof(Req));
        Req.TargetBoHandle = Desc->BoHandle;
        Req.TargetWidth = Desc->Width;
        Req.TargetHeight = Desc->Height;
        Req.TargetPitchPixels = Desc->PitchPixels;
        Req.ClearColorArgb = Argb;
        Req.ScissorX = X;
        Req.ScissorY = Y;
        Req.ScissorWidth = W;
        Req.ScissorHeight = H;
        Req.ColorMask = Mask;
        Req.Flags = PS4GPU_DRAW_FLAG_CLEAR_FIRST | PS4GPU_DRAW_FLAG_CLEAR_ONLY |
                    (Scissor ? PS4GPU_DRAW_FLAG_SCISSOR : 0u) |
                    (Mask != 0xFu ? PS4GPU_DRAW_FLAG_COLOR_MASK : 0u);
        Status = Ps4KmtGfx3dDrawBoEx2(Kmt, &Req);
        Fence = Req.Fence;
    }
    if (Status != 0)
        return FALSE;
    State->Host.MarkDefaultFbHwDirty(State->Host.Context, Front, Fence, PS4GPU_RING_GFX);
    return TRUE;
}

static VOID
Ps4FboClearDefaultColorSlots(PPS4OGL_FBO_STATE State, GLint First, GLint End, ULONG Argb,
                            const GLfloat Linear[4], const char *Where)
{
    PS4OGL_HW_SURFACE_DESC Desc, Front;
    PPS4KMT_DEVICE Kmt = Ps4FboGetKmt(State);
    ULONG MainMask = 0u, FrontMask = 0u;

    for (GLint Slot = First; Slot < End; ++Slot)
    {
        BOOL MainTarget, FrontTarget;
        ULONG Mask = State->Host.GetColorMask ? State->Host.GetColorMask(State->Host.Context, Slot) & 0xFu : 0xFu;
        Ps4OglFboDefaultColorTargets(State, Slot, &MainTarget, &FrontTarget);
        if (MainTarget)
            MainMask |= Mask;
        if (FrontTarget)
            FrontMask |= Mask;
    }
    if ((MainMask | FrontMask) == 0u)
        return;
    if (!Kmt || !State->Host.MarkDefaultFbHwDirty ||
        (MainMask && (!State->Host.GetDefaultFb || !State->Host.GetDefaultFb(State->Host.Context, &Desc))) ||
        (FrontMask && (!State->Host.GetFrontDrawFb || !State->Host.GetFrontDrawFb(State->Host.Context, &Front))))
    {
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, Where);
        return;
    }

    if (State->Host.FlushDefaultFb)
        State->Host.FlushDefaultFb(State->Host.Context, FALSE);
    if ((MainMask && !Ps4FboClearDefaultColorTarget(State, Kmt, &Desc, FALSE, Argb, Linear, MainMask)) ||
        (FrontMask && !Ps4FboClearDefaultColorTarget(State, Kmt, &Front, TRUE, Argb, Linear, FrontMask)))
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, Where);
}

VOID
Ps4OglFboClearDefaultColor(PPS4OGL_FBO_STATE State, ULONG Argb,
                          const GLfloat Linear[4], const char *Where)
{
    Ps4FboClearDefaultColorSlots(State, 0, PS4OGL_FBO_MAX_COLOR_ATTACH, Argb, Linear, Where);
}

static VOID
Ps4FboClearColorBuffer(PPS4OGL_FBO_STATE State, GLint drawbuffer, const GLfloat *value, const char *Where)
{
    ULONG Argb, ColorMask = 0xFu;
    GLint ScX = 0, ScY = 0;
    GLsizei ScW = 0, ScH = 0;
    BOOL UseScissor = FALSE;

    Argb = ((ULONG)Ps4FboClampU8(value[3]) << 24) |
           ((ULONG)Ps4FboClampU8(value[0]) << 16) |
           ((ULONG)Ps4FboClampU8(value[1]) << 8) |
           (ULONG)Ps4FboClampU8(value[2]);

    if (State->DrawFbo == 0u)
    {
        Ps4FboClearDefaultColorSlots(State, drawbuffer, drawbuffer + 1, Argb, value, Where);
        return;
    }

    if (State->Host.GetColorMask)
        ColorMask = State->Host.GetColorMask(State->Host.Context, (GLuint)drawbuffer) & 0xFu;
    if (State->Host.GetScissor)
        UseScissor = State->Host.GetScissor(State->Host.Context, &ScX, &ScY, &ScW, &ScH);
    if (UseScissor && (ScW <= 0 || ScH <= 0))
        return;
    if (UseScissor && ScX < 0) { ScW += ScX; ScX = 0; }
    if (UseScissor && ScY < 0) { ScH += ScY; ScY = 0; }
    if (UseScissor && (ScW <= 0 || ScH <= 0))
        return;

    if (!Ps4FboClearDrawColor(State, drawbuffer, Argb, value, UseScissor,
                             (ULONG)ScX, (ULONG)ScY, (ULONG)ScW, (ULONG)ScH, ColorMask))
        State->Host.SetError(State->Host.Context, GL_INVALID_OPERATION, Where);
}

static VOID
Ps4FboClearDepthStencilBuffer(PPS4OGL_FBO_STATE State, BOOL Depth, BOOL Stencil,
                              GLfloat DepthValue, GLuint StencilValue, const char *Where)
{
    if (State->DrawFbo == 0u)
    {
        if (State->Host.ClearDefaultDepthStencil)
            State->Host.ClearDefaultDepthStencil(State->Host.Context, Depth, Stencil,
                                                 DepthValue, StencilValue);
    }
    else
    {
        PS4OGL_FRAMEBUFFER_OBJ *Fbo = Ps4FboFindFbo(State, State->DrawFbo, FALSE);
        if (Fbo)
        {
            GLint ScX = 0, ScY = 0;
            GLsizei ScW = 0, ScH = 0;
            GLfloat IgnoredDepth;
            GLuint IgnoredStencil;
            BOOL DepthMask = TRUE;
            ULONG StencilMask = 0xFFu;
            BOOL UseScissor = State->Host.GetScissor &&
                State->Host.GetScissor(State->Host.Context, &ScX, &ScY, &ScW, &ScH);
            if (UseScissor && (ScW <= 0 || ScH <= 0))
                return;
            if (UseScissor && ScX < 0) { ScW += ScX; ScX = 0; }
            if (UseScissor && ScY < 0) { ScH += ScY; ScY = 0; }
            if (UseScissor && (ScW <= 0 || ScH <= 0))
                return;
            if (State->Host.GetClearDepthStencil)
                State->Host.GetClearDepthStencil(State->Host.Context, &IgnoredDepth, &IgnoredStencil,
                                                 &DepthMask, &StencilMask);
            Ps4FboClearNamedDepthStencil(State, Fbo, Depth && DepthMask, Stencil,
                                        DepthValue, StencilValue, (UCHAR)StencilMask,
                                        UseScissor, (ULONG)ScX, (ULONG)ScY,
                                        (ULONG)ScW, (ULONG)ScH, Where);
        }
    }
}

static void APIENTRY
Ps4Fbo_glClearBufferfv(GLenum buffer, GLint drawbuffer, const GLfloat *value)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    const char *Where = "glClearBufferfv";

    if (!State || !Ps4FboValidateClearBuffer(State, buffer, drawbuffer, TRUE, GL_DEPTH, Where) ||
        !value || !Ps4FboCanClearBuffer(State, Where))
        return;
    if (buffer == GL_COLOR)
        Ps4FboClearColorBuffer(State, drawbuffer, value, Where);
    else
        Ps4FboClearDepthStencilBuffer(State, TRUE, FALSE, value[0], 0u, "glClearBufferfv");
}

static void APIENTRY
Ps4Fbo_glClearBufferiv(GLenum buffer, GLint drawbuffer, const GLint *value)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    const char *Where = "glClearBufferiv";

    if (!State || !Ps4FboValidateClearBuffer(State, buffer, drawbuffer, TRUE, GL_STENCIL, Where) ||
        !value || !Ps4FboCanClearBuffer(State, Where))
        return;
    if (buffer == GL_STENCIL)
        Ps4FboClearDepthStencilBuffer(State, FALSE, TRUE, 1.0f, (GLuint)value[0], "glClearBufferiv");
    else
    {
        GLfloat F[4];
        F[0] = (GLfloat)value[0];
        F[1] = (GLfloat)value[1];
        F[2] = (GLfloat)value[2];
        F[3] = (GLfloat)value[3];
        Ps4FboClearColorBuffer(State, drawbuffer, F, Where);
    }
}

static void APIENTRY
Ps4Fbo_glClearBufferuiv(GLenum buffer, GLint drawbuffer, const GLuint *value)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    const char *Where = "glClearBufferuiv";
    GLfloat F[4];

    if (!State || !Ps4FboValidateClearBuffer(State, buffer, drawbuffer, TRUE, GL_NONE, Where) ||
        !value || !Ps4FboCanClearBuffer(State, Where))
        return;
    F[0] = (GLfloat)value[0];
    F[1] = (GLfloat)value[1];
    F[2] = (GLfloat)value[2];
    F[3] = (GLfloat)value[3];
    Ps4FboClearColorBuffer(State, drawbuffer, F, Where);
}

static void APIENTRY
Ps4Fbo_glClearBufferfi(GLenum buffer, GLint drawbuffer, GLfloat depth, GLint stencil)
{
    PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
    const char *Where = "glClearBufferfi";
    if (!State || !Ps4FboValidateClearBuffer(State, buffer, drawbuffer, FALSE, GL_DEPTH_STENCIL, Where) ||
        !Ps4FboCanClearBuffer(State, Where))
        return;
    Ps4FboClearDepthStencilBuffer(State, TRUE, TRUE, depth, (GLuint)stencil, "glClearBufferfi");
}

static void APIENTRY
Ps4Fbo_glInvalidateFramebuffer(GLenum target, GLsizei numAttachments, const GLenum *attachments)
{
    (void)target; (void)numAttachments; (void)attachments;
}

static void APIENTRY
Ps4Fbo_glInvalidateSubFramebuffer(
    GLenum target, GLsizei numAttachments, const GLenum *attachments,
    GLint x, GLint y, GLsizei width, GLsizei height)
{
    (void)target; (void)numAttachments; (void)attachments;
    (void)x; (void)y; (void)width; (void)height;
}

static void APIENTRY
Ps4Fbo_glTextureBarrier(void)
{
}

/* =========================================================================
 * Proc Address Lookup
 * ========================================================================= */

typedef struct _PS4OGL_FBO_PROC_ENTRY
{
    LPCSTR Name;
    PROC   Proc;
} PS4OGL_FBO_PROC_ENTRY;

static const PS4OGL_FBO_PROC_ENTRY g_Ps4OglFboProcs[] =
{
    /* Renderbuffers (Core / ARB / EXT) */
    { "glGenRenderbuffers",                    (PROC)Ps4Fbo_glGenRenderbuffers },
    { "glGenRenderbuffersEXT",                 (PROC)Ps4Fbo_glGenRenderbuffers },
    { "glDeleteRenderbuffers",                 (PROC)Ps4Fbo_glDeleteRenderbuffers },
    { "glDeleteRenderbuffersEXT",              (PROC)Ps4Fbo_glDeleteRenderbuffers },
    { "glBindRenderbuffer",                    (PROC)Ps4Fbo_glBindRenderbuffer },
    { "glBindRenderbufferEXT",                 (PROC)Ps4Fbo_glBindRenderbuffer },
    { "glIsRenderbuffer",                      (PROC)Ps4Fbo_glIsRenderbuffer },
    { "glIsRenderbufferEXT",                   (PROC)Ps4Fbo_glIsRenderbuffer },
    { "glRenderbufferStorage",                 (PROC)Ps4Fbo_glRenderbufferStorage },
    { "glRenderbufferStorageEXT",              (PROC)Ps4Fbo_glRenderbufferStorage },
    { "glRenderbufferStorageMultisample",      (PROC)Ps4Fbo_glRenderbufferStorageMultisample },
    { "glRenderbufferStorageMultisampleEXT",   (PROC)Ps4Fbo_glRenderbufferStorageMultisample },
    { "glGetRenderbufferParameteriv",          (PROC)Ps4Fbo_glGetRenderbufferParameteriv },
    { "glGetRenderbufferParameterivEXT",       (PROC)Ps4Fbo_glGetRenderbufferParameteriv },

    /* Framebuffers (Core / ARB / EXT) */
    { "glGenFramebuffers",                     (PROC)Ps4Fbo_glGenFramebuffers },
    { "glGenFramebuffersEXT",                  (PROC)Ps4Fbo_glGenFramebuffers },
    { "glDeleteFramebuffers",                  (PROC)Ps4Fbo_glDeleteFramebuffers },
    { "glDeleteFramebuffersEXT",               (PROC)Ps4Fbo_glDeleteFramebuffers },
    { "glBindFramebuffer",                     (PROC)Ps4Fbo_glBindFramebuffer },
    { "glBindFramebufferEXT",                  (PROC)Ps4Fbo_glBindFramebuffer },
    { "glIsFramebuffer",                       (PROC)Ps4Fbo_glIsFramebuffer },
    { "glIsFramebufferEXT",                    (PROC)Ps4Fbo_glIsFramebuffer },
    { "glCheckFramebufferStatus",              (PROC)Ps4Fbo_glCheckFramebufferStatus },
    { "glCheckFramebufferStatusEXT",           (PROC)Ps4Fbo_glCheckFramebufferStatus },
    { "glFramebufferTexture",                  (PROC)Ps4Fbo_glFramebufferTexture },
    { "glFramebufferTextureARB",               (PROC)Ps4Fbo_glFramebufferTexture },
    { "glFramebufferTexture1D",                (PROC)Ps4Fbo_glFramebufferTexture1D },
    { "glFramebufferTexture1DEXT",             (PROC)Ps4Fbo_glFramebufferTexture1D },
    { "glFramebufferTexture2D",                (PROC)Ps4Fbo_glFramebufferTexture2D },
    { "glFramebufferTexture2DEXT",             (PROC)Ps4Fbo_glFramebufferTexture2D },
    { "glFramebufferTexture3D",                (PROC)Ps4Fbo_glFramebufferTexture3D },
    { "glFramebufferTexture3DEXT",             (PROC)Ps4Fbo_glFramebufferTexture3D },
    { "glFramebufferTextureLayer",             (PROC)Ps4Fbo_glFramebufferTextureLayer },
    { "glFramebufferTextureLayerARB",          (PROC)Ps4Fbo_glFramebufferTextureLayer },
    { "glFramebufferTextureLayerEXT",          (PROC)Ps4Fbo_glFramebufferTextureLayer },
    { "glFramebufferRenderbuffer",             (PROC)Ps4Fbo_glFramebufferRenderbuffer },
    { "glFramebufferRenderbufferEXT",          (PROC)Ps4Fbo_glFramebufferRenderbuffer },
    { "glGetFramebufferAttachmentParameteriv",    (PROC)Ps4Fbo_glGetFramebufferAttachmentParameteriv },
    { "glGetFramebufferAttachmentParameterivEXT", (PROC)Ps4Fbo_glGetFramebufferAttachmentParameteriv },

    /* Blit & Mipmap */
    { "glBlitFramebuffer",                     (PROC)Ps4Fbo_glBlitFramebuffer },
    { "glBlitFramebufferEXT",                  (PROC)Ps4Fbo_glBlitFramebuffer },
    { "glGenerateMipmap",                      (PROC)Ps4Fbo_glGenerateMipmap },
    { "glGenerateMipmapEXT",                   (PROC)Ps4Fbo_glGenerateMipmap },

    /* DrawBuffers & ClearBuffer */
    { "glDrawBuffers",                         (PROC)Ps4Fbo_glDrawBuffers },
    { "glDrawBuffersARB",                      (PROC)Ps4Fbo_glDrawBuffers },
    { "glDrawBuffersEXT",                      (PROC)Ps4Fbo_glDrawBuffers },
    { "glClearBufferfv",                       (PROC)Ps4Fbo_glClearBufferfv },
    { "glClearBufferiv",                       (PROC)Ps4Fbo_glClearBufferiv },
    { "glClearBufferuiv",                      (PROC)Ps4Fbo_glClearBufferuiv },
    { "glClearBufferfi",                       (PROC)Ps4Fbo_glClearBufferfi },
    { "glInvalidateFramebuffer",               (PROC)Ps4Fbo_glInvalidateFramebuffer },
    { "glInvalidateSubFramebuffer",            (PROC)Ps4Fbo_glInvalidateSubFramebuffer },

    /* 1D/3D/Storage/Multisample/Compressed/Buffer Textures */
    { "glTexImage1D",                          (PROC)Ps4OglFbo_glTexImage1D },
    { "glTexSubImage1D",                       (PROC)Ps4OglFbo_glTexSubImage1D },
    { "glTexImage3D",                          (PROC)Ps4Fbo_glTexImage3D },
    { "glTexImage3DEXT",                       (PROC)Ps4Fbo_glTexImage3D },
    { "glTexSubImage3D",                       (PROC)Ps4Fbo_glTexSubImage3D },
    { "glTexSubImage3DEXT",                    (PROC)Ps4Fbo_glTexSubImage3D },
    { "glCopyTexSubImage3D",                   (PROC)Ps4Fbo_glCopyTexSubImage3D },
    { "glTexStorage1D",                        (PROC)Ps4Fbo_glTexStorage1D },
    { "glTexStorage2D",                        (PROC)Ps4Fbo_glTexStorage2D },
    { "glTexStorage3D",                        (PROC)Ps4Fbo_glTexStorage3D },
    { "glTexImage2DMultisample",               (PROC)Ps4Fbo_glTexImage2DMultisample },
    { "glTexImage3DMultisample",               (PROC)Ps4Fbo_glTexImage3DMultisample },
    { "glCompressedTexImage2D",                (PROC)Ps4Fbo_glCompressedTexImage2D },
    { "glCompressedTexImage2DARB",             (PROC)Ps4Fbo_glCompressedTexImage2D },
    { "glCompressedTexSubImage2D",             (PROC)Ps4Fbo_glCompressedTexSubImage2D },
    { "glCompressedTexSubImage2DARB",          (PROC)Ps4Fbo_glCompressedTexSubImage2D },
    { "glCompressedTexImage3D",                (PROC)Ps4Fbo_glCompressedTexImage3D },
    { "glCompressedTexImage3DARB",             (PROC)Ps4Fbo_glCompressedTexImage3D },
    { "glCompressedTexSubImage3D",             (PROC)Ps4Fbo_glCompressedTexSubImage3D },
    { "glCompressedTexSubImage3DARB",          (PROC)Ps4Fbo_glCompressedTexSubImage3D },
    { "glGetCompressedTexImage",               (PROC)Ps4Fbo_glGetCompressedTexImage },
    { "glGetCompressedTexImageARB",            (PROC)Ps4Fbo_glGetCompressedTexImage },
    { "glTexBuffer",                           (PROC)Ps4Fbo_glTexBuffer },
    { "glTexBufferARB",                        (PROC)Ps4Fbo_glTexBuffer },
    { "glTextureBarrier",                      (PROC)Ps4Fbo_glTextureBarrier },
    { "glTextureBarrierNV",                    (PROC)Ps4Fbo_glTextureBarrier },
};

PROC
Ps4OglFboGetProcAddress(
    _In_ LPCSTR ProcName)
{
    ULONG i;

    if (!ProcName)
        return NULL;

    for (i = 0u; i < (ULONG)(sizeof(g_Ps4OglFboProcs) / sizeof(g_Ps4OglFboProcs[0])); i++)
    {
        if (strcmp(ProcName, g_Ps4OglFboProcs[i].Name) == 0)
            return g_Ps4OglFboProcs[i].Proc;
    }

    return NULL;
}
