/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hardware-backed OpenGL 2D Textures, Renderbuffers, FBOs,
 *              and sDMA0/GFX7 glBlitFramebuffer acceleration for WineD3D
 *              (DirectDraw, Direct3D 7/8/9/10/11) and OpenGL 3.2/3.3 Core.
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#ifndef PS4OGL_FBO_H
#define PS4OGL_FBO_H

#include <windef.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <ps4/ps4gpu_uapi.h>
#include <ps4/ps4kmt.h>

#define PS4OGL_MAX_TEXTURE_BUFFER_SIZE 65536u

struct _PS4OGL_GL3_BUFFER;

typedef struct _PS4OGL_BUFFER_TEXTURE_VIEW
{
    struct _PS4OGL_GL3_BUFFER *Buffer;
    const UCHAR *Data;
    ULONG Width;
    ULONG Bytes;
    PS4_3D_FORMAT Format;
} PS4OGL_BUFFER_TEXTURE_VIEW;

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * OpenGL FBO / RBO / Blit / Texture / PixelStore Constants
 * ========================================================================= */

#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER                                  0x8D40
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER                             0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER                             0x8CA9
#endif
#ifndef GL_RENDERBUFFER
#define GL_RENDERBUFFER                                 0x8D41
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING                          0x8CA6
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#define GL_DRAW_FRAMEBUFFER_BINDING                     0x8CA6
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING                     0x8CAA
#endif
#ifndef GL_RENDERBUFFER_BINDING
#define GL_RENDERBUFFER_BINDING                         0x8CA7
#endif
#ifndef GL_MAX_RENDERBUFFER_SIZE
#define GL_MAX_RENDERBUFFER_SIZE                        0x84E8
#endif
#ifndef GL_MAX_COLOR_ATTACHMENTS
#define GL_MAX_COLOR_ATTACHMENTS                        0x8CDF
#endif
#ifndef GL_MAX_SAMPLES
#define GL_MAX_SAMPLES                                  0x8D57
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0                            0x8CE0
#endif
#ifndef GL_COLOR_ATTACHMENT31
#define GL_COLOR_ATTACHMENT31                           0x8CFF
#endif
#ifndef GL_DEPTH_ATTACHMENT
#define GL_DEPTH_ATTACHMENT                             0x8D00
#endif
#ifndef GL_STENCIL_ATTACHMENT
#define GL_STENCIL_ATTACHMENT                           0x8D20
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
#define GL_DEPTH_STENCIL_ATTACHMENT                     0x821A
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE                         0x8CD5
#endif
#ifndef GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT
#define GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT            0x8CD6
#endif
#ifndef GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT
#define GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT    0x8CD7
#endif
#ifndef GL_FRAMEBUFFER_UNSUPPORTED
#define GL_FRAMEBUFFER_UNSUPPORTED                      0x8CDD
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE
#define GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE           0x8CD0
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME
#define GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME           0x8CD1
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL
#define GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL         0x8CD2
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE
#define GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE 0x8CD3
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER
#define GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER         0x8CD4
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING
#define GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING        0x8210
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE
#define GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE        0x8211
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE
#define GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE              0x8212
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE
#define GL_FRAMEBUFFER_ATTACHMENT_GREEN_SIZE            0x8213
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE
#define GL_FRAMEBUFFER_ATTACHMENT_BLUE_SIZE             0x8214
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE
#define GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE            0x8215
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE
#define GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE            0x8216
#endif
#ifndef GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE
#define GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE          0x8217
#endif
#ifndef GL_UNSIGNED_NORMALIZED
#define GL_UNSIGNED_NORMALIZED                          0x8C17
#endif
#ifndef GL_RENDERBUFFER_WIDTH
#define GL_RENDERBUFFER_WIDTH                           0x8D42
#endif
#ifndef GL_RENDERBUFFER_HEIGHT
#define GL_RENDERBUFFER_HEIGHT                          0x8D43
#endif
#ifndef GL_RENDERBUFFER_INTERNAL_FORMAT
#define GL_RENDERBUFFER_INTERNAL_FORMAT                 0x8D44
#endif
#ifndef GL_RENDERBUFFER_RED_SIZE
#define GL_RENDERBUFFER_RED_SIZE                        0x8D50
#endif
#ifndef GL_RENDERBUFFER_GREEN_SIZE
#define GL_RENDERBUFFER_GREEN_SIZE                      0x8D51
#endif
#ifndef GL_RENDERBUFFER_BLUE_SIZE
#define GL_RENDERBUFFER_BLUE_SIZE                       0x8D52
#endif
#ifndef GL_RENDERBUFFER_ALPHA_SIZE
#define GL_RENDERBUFFER_ALPHA_SIZE                      0x8D53
#endif
#ifndef GL_RENDERBUFFER_DEPTH_SIZE
#define GL_RENDERBUFFER_DEPTH_SIZE                      0x8D54
#endif
#ifndef GL_RENDERBUFFER_STENCIL_SIZE
#define GL_RENDERBUFFER_STENCIL_SIZE                    0x8D55
#endif
#ifndef GL_RENDERBUFFER_SAMPLES
#define GL_RENDERBUFFER_SAMPLES                         0x8CAB
#endif
#ifndef GL_BGRA
#define GL_BGRA                                         0x80E1
#endif
#ifndef GL_BGR
#define GL_BGR                                          0x80E0
#endif
#ifndef GL_UNSIGNED_INT_8_8_8_8_REV
#define GL_UNSIGNED_INT_8_8_8_8_REV                     0x8367
#endif
#ifndef GL_UNSIGNED_INT_8_8_8_8
#define GL_UNSIGNED_INT_8_8_8_8                         0x8035
#endif
#ifndef GL_UNSIGNED_SHORT_5_6_5
#define GL_UNSIGNED_SHORT_5_6_5                         0x8363
#endif
#ifndef GL_UNSIGNED_SHORT_5_6_5_REV
#define GL_UNSIGNED_SHORT_5_6_5_REV                     0x8364
#endif
#ifndef GL_UNSIGNED_SHORT_5_5_5_1
#define GL_UNSIGNED_SHORT_5_5_5_1                       0x8034
#endif
#ifndef GL_UNSIGNED_SHORT_1_5_5_5_REV
#define GL_UNSIGNED_SHORT_1_5_5_5_REV                   0x8366
#endif
#ifndef GL_UNSIGNED_SHORT_4_4_4_4
#define GL_UNSIGNED_SHORT_4_4_4_4                       0x8033
#endif
#ifndef GL_UNSIGNED_SHORT_4_4_4_4_REV
#define GL_UNSIGNED_SHORT_4_4_4_4_REV                   0x8365
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT                                   0x140B
#endif
#ifndef GL_DEPTH_STENCIL
#define GL_DEPTH_STENCIL                                0x84F9
#endif
#ifndef GL_UNSIGNED_INT_24_8
#define GL_UNSIGNED_INT_24_8                            0x84FA
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8                             0x88F0
#endif
#ifndef GL_DEPTH32F_STENCIL8
#define GL_DEPTH32F_STENCIL8                            0x8CAD
#endif
#ifndef GL_DEPTH_COMPONENT16
#define GL_DEPTH_COMPONENT16                            0x81A5
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24                            0x81A6
#endif
#ifndef GL_DEPTH_COMPONENT32
#define GL_DEPTH_COMPONENT32                            0x81A7
#endif
#ifndef GL_DEPTH_COMPONENT32F
#define GL_DEPTH_COMPONENT32F                           0x8CAC
#endif
#ifndef GL_SRGB8_ALPHA8
#define GL_SRGB8_ALPHA8                                 0x8C43
#endif
#ifndef GL_SRGB8
#define GL_SRGB8                                        0x8C41
#endif
#ifndef GL_SRGB_ALPHA
#define GL_SRGB_ALPHA                                   0x8C42
#endif
#ifndef GL_R8
#define GL_R8                                           0x8229
#endif
#ifndef GL_RG8
#define GL_RG8                                          0x822B
#endif
#ifndef GL_RG
#define GL_RG                                           0x8227
#endif
#ifndef GL_R16F
#define GL_R16F                                         0x822D
#endif
#ifndef GL_RG16F
#define GL_RG16F                                        0x822F
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F                                      0x881A
#endif
#ifndef GL_RGB16F
#define GL_RGB16F                                       0x881B
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F                                      0x8814
#endif
#ifndef GL_RGB32F
#define GL_RGB32F                                       0x8815
#endif
#ifndef GL_RGB10_A2
#define GL_RGB10_A2                                     0x8059
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE                                0x812F
#endif
#ifndef GL_TEXTURE_BINDING_2D
#define GL_TEXTURE_BINDING_2D                           0x8069
#endif
#ifndef GL_TEXTURE_3D
#define GL_TEXTURE_3D                                   0x806F
#endif
#ifndef GL_TEXTURE_1D_ARRAY
#define GL_TEXTURE_1D_ARRAY                             0x8C18
#endif
#ifndef GL_TEXTURE_2D_ARRAY
#define GL_TEXTURE_2D_ARRAY                             0x8C1A
#endif
#ifndef GL_TEXTURE_CUBE_MAP
#define GL_TEXTURE_CUBE_MAP                             0x8513
#endif
#ifndef GL_TEXTURE_CUBE_MAP_POSITIVE_X
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X                  0x8515
#endif
#ifndef GL_TEXTURE_CUBE_MAP_NEGATIVE_Z
#define GL_TEXTURE_CUBE_MAP_NEGATIVE_Z                  0x851A
#endif
#ifndef GL_TEXTURE_BUFFER
#define GL_TEXTURE_BUFFER                               0x8C2A
#endif
#ifndef GL_TEXTURE_2D_MULTISAMPLE
#define GL_TEXTURE_2D_MULTISAMPLE                       0x9100
#endif
#ifndef GL_TEXTURE_BASE_LEVEL
#define GL_TEXTURE_BASE_LEVEL                           0x813C
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL                            0x813D
#endif
#ifndef GL_TEXTURE_IMMUTABLE_FORMAT
#define GL_TEXTURE_IMMUTABLE_FORMAT                     0x912F
#endif
#ifndef GL_TEXTURE_IMMUTABLE_LEVELS
#define GL_TEXTURE_IMMUTABLE_LEVELS                     0x82DF
#endif
#ifndef GL_TEXTURE_WRAP_R
#define GL_TEXTURE_WRAP_R                               0x8072
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT                   0x84FE
#endif
#ifndef GL_TEXTURE_COMPARE_MODE
#define GL_TEXTURE_COMPARE_MODE                         0x884C
#endif
#ifndef GL_TEXTURE_COMPARE_FUNC
#define GL_TEXTURE_COMPARE_FUNC                         0x884D
#endif
#ifndef GL_TEXTURE_SWIZZLE_R
#define GL_TEXTURE_SWIZZLE_R                            0x8E42
#endif
#ifndef GL_TEXTURE_SWIZZLE_G
#define GL_TEXTURE_SWIZZLE_G                            0x8E43
#endif
#ifndef GL_TEXTURE_SWIZZLE_B
#define GL_TEXTURE_SWIZZLE_B                            0x8E44
#endif
#ifndef GL_TEXTURE_SWIZZLE_A
#define GL_TEXTURE_SWIZZLE_A                            0x8E45
#endif
#ifndef GL_TEXTURE_SWIZZLE_RGBA
#define GL_TEXTURE_SWIZZLE_RGBA                         0x8E46
#endif
#ifndef GL_PIXEL_PACK_BUFFER
#define GL_PIXEL_PACK_BUFFER                            0x88EB
#endif
#ifndef GL_PIXEL_UNPACK_BUFFER
#define GL_PIXEL_UNPACK_BUFFER                          0x88EC
#endif
#ifndef GL_PIXEL_PACK_BUFFER_BINDING
#define GL_PIXEL_PACK_BUFFER_BINDING                    0x88ED
#endif
#ifndef GL_PIXEL_UNPACK_BUFFER_BINDING
#define GL_PIXEL_UNPACK_BUFFER_BINDING                  0x88EF
#endif

#define PS4OGL_MAX_COMBINED_TEX_UNITS   32
#define PS4OGL_FBO_MAX_COLOR_ATTACH     8u

typedef struct _PS4OGL_FBO_STATE *PPS4OGL_FBO_STATE;

#define PS4OGL_FBO_MAX_VOLUME_DIM 256u

/* Describes a hardware-addressable 32-bit B8G8R8A8 render target or texture BO */
typedef struct _PS4OGL_HW_SURFACE_DESC
{
    ULONG     BoHandle;
    ULONG     Width;
    ULONG     Height;
    ULONG     Depth;
    ULONG     PitchPixels;
    ULONG     BaseRow;
    BOOL      IsDefaultFb;     /* TRUE = top-down scanout TargetBo; FALSE = OpenGL bottom-up FBO/Tex BO */
    BOOL      IsDepthStencil;  /* TRUE = depth/stencil 1D micro-tiled CIK DB surface */
    BOOL      TexNearest;      /* For textures: TRUE = GL_NEAREST, FALSE = bilinear */
    BOOL      TexRepeat;       /* For textures: TRUE = GL_REPEAT, FALSE = clamp-to-edge */
    GLenum    InternalFormat;
    ULONGLONG LastFence;
    ULONG     LastFenceRing;   /* PS4GPU_RING_GFX or PS4GPU_RING_SDMA0 */
} PS4OGL_HW_SURFACE_DESC, *PPS4OGL_HW_SURFACE_DESC;

/* Full texture sampler parameters queried from a bound texture object */
typedef struct _PS4OGL_HW_SAMPLER_DESC
{
    GLenum  MinFilter;
    GLenum  MagFilter;
    GLenum  WrapS;
    GLenum  WrapT;
    GLenum  WrapR;
    GLenum  CompareMode;
    GLenum  CompareFunc;
    GLfloat MinLod;
    GLfloat MaxLod;
    GLfloat LodBias;
    GLfloat BorderColor[4];
} PS4OGL_HW_SAMPLER_DESC, *PPS4OGL_HW_SAMPLER_DESC;

/* OpenGL signed normalized color parameter conversion (not the Iiv/Iuiv API). */
static inline GLfloat
Ps4OglBorderColorFromInt(GLint Value)
{
    return (GLfloat)((2.0 * Value + 1.0) / 4294967295.0);
}

static inline GLint
Ps4OglBorderColorToInt(GLfloat Value)
{
    if (Value != Value)
        return 0;
    if (Value > 1.0f)
        Value = 1.0f;
    if (Value < -1.0f)
        Value = -1.0f;
    return (GLint)((4294967295.0 * Value - 1.0) * 0.5);
}

/*
 * Host callbacks supplied by ps4ogl.c so ps4ogl_fbo.c can access the KMT device,
 * default window framebuffer TargetBo, and PBO buffers cleanly without circular deps.
 */
typedef struct _PS4OGL_FBO_HOST
{
    PVOID Context;

    /* Returns KMT device handle (NULL if HW unavailable) */
    PPS4KMT_DEVICE (*GetKmtDevice)(PVOID Ctx);

    /* Ensure default window TargetBo exists and return its descriptor */
    BOOL (*GetDefaultFb)(PVOID Ctx, PPS4OGL_HW_SURFACE_DESC OutDesc);
    BOOL (*GetDefaultDrawFb)(PVOID Ctx, PPS4OGL_HW_SURFACE_DESC OutDesc);
    BOOL (*GetFrontDrawFb)(PVOID Ctx, PPS4OGL_HW_SURFACE_DESC OutDesc);
    BOOL (*GetDefaultDepthStencil)(PVOID Ctx, PPS4OGL_HW_SURFACE_DESC OutDesc);

    /* Return the synchronized bottom-up BGRA8 drawable for client reads. */
    const ULONG *(*GetDefaultColorReadback)(PVOID Ctx, ULONG *Width, ULONG *Height);

    /* Return the retained front image as a top-down BO or bottom-up CPU pixels. */
    BOOL (*GetFrontColorReadback)(PVOID Ctx, PPS4OGL_HW_SURFACE_DESC Desc, const ULONG **Pixels);

    /* Flush any pending HW batch or clear on the default framebuffer */
    VOID (*FlushDefaultFb)(PVOID Ctx, BOOL WaitIdle);

    /* Mark default framebuffer as modified by HW and record its latest fence */
    VOID (*MarkDefaultFbHwDirty)(PVOID Ctx, BOOL Front, ULONGLONG Fence, ULONG Ring);

    /* Record latest GPU read fence on the default framebuffer without marking it dirty */
    VOID (*MarkDefaultFbReadUsed)(PVOID Ctx, BOOL Front, ULONGLONG Fence, ULONG Ring);

    VOID (*RecordFence)(PVOID Ctx, ULONGLONG Fence, ULONG Ring);

    /* Query current GL state needed by clear/blit/draw */
    VOID (*GetClearColor)(PVOID Ctx, PULONG OutArgb, GLfloat OutLinear[4]);
    VOID (*GetClearDepthStencil)(
        PVOID Ctx,
        GLfloat *OutDepth,
        GLuint *OutStencil,
        BOOL *OutDepthMask,
        ULONG *OutStencilWriteMask);
    VOID (*ClearDefaultDepthStencil)(
        PVOID Ctx,
        BOOL ClearDepth,
        BOOL ClearStencil,
        GLfloat DepthVal,
        GLuint StencilVal);
    VOID (*GetViewport)(PVOID Ctx, GLint *OutX, GLint *OutY, GLsizei *OutW, GLsizei *OutH);
    BOOL (*GetScissor)(PVOID Ctx, GLint *OutX, GLint *OutY, GLsizei *OutW, GLsizei *OutH);
    ULONG (*GetColorMask)(PVOID Ctx, GLuint DrawBuffer);

    /* PBO access (delegated to ps4ogl_gl3.c buffer table): returns NULL for an unavailable range. */
    UCHAR *(*GetPboPtr)(PVOID Ctx, BOOL IsUnpack, SIZE_T Offset, SIZE_T Size);
    BOOL (*IsPboBound)(PVOID Ctx, BOOL IsUnpack);
    VOID (*SetError)(PVOID Ctx, GLenum Error, LPCSTR Where);
    BOOL (*SatisfyServerSync)(PVOID Ctx);

    /* Draw a textured quad on GFX7 using EX2 (used by glBlitFramebuffer for stretch/Y-flip) */
    BOOL (*SubmitQuadEx2)(
        PVOID Ctx,
        const PS4OGL_HW_SURFACE_DESC *Dst,
        const PS4OGL_HW_SURFACE_DESC *Src,
        const PS4GPU_VERTEX *Verts,
        ULONG VertexCount,
        ULONG ExtraFlags,
        ULONG ScissorX,
        ULONG ScissorY,
        ULONG ScissorW,
        ULONG ScissorH,
        PULONGLONG OutFence);

    /* Draw one quad that samples Src and writes Dst, either of which may be a float image.
     * Verts is a strip of position, texture coordinate, and channels to keep, with memory row 0
     * at the top. Rect is the written area {left, top, right, bottom} in rows after BaseRow. */
    BOOL (*SubmitConvertQuad)(
        PVOID Ctx,
        const PS4OGL_HW_SURFACE_DESC *Dst,
        const PS4OGL_HW_SURFACE_DESC *Src,
        const GLfloat Verts[4][12],
        const ULONG Rect[4],
        BOOL Linear,
        PULONGLONG OutFence);
} PS4OGL_FBO_HOST, *PPS4OGL_FBO_HOST;

USHORT Ps4FboFloatToHalf(float Value);
GLenum Ps4OglDepthStencilScalarType(GLenum Type, ULONG *Bytes);
void Ps4OglPackDepthStencilSample(
    UCHAR *Dest, ULONG Bytes, GLenum Format, GLenum Type, BOOL Swap, GLfloat Depth, UCHAR Stencil);

/* Lifecycle */
typedef struct _PS4OGL_FBO_SHARE_GROUP *PPS4OGL_FBO_SHARE_GROUP;
PPS4OGL_FBO_SHARE_GROUP Ps4OglFboCreateShareGroup(
    _In_ const PS4OGL_FBO_HOST *Host);
VOID Ps4OglFboDestroyShareGroup(
    _In_opt_ PPS4OGL_FBO_SHARE_GROUP Share);
PPS4OGL_FBO_STATE Ps4OglFboCreateState(
    _In_ PPS4OGL_FBO_SHARE_GROUP Share,
    _In_ BOOL CoreProfile,
    _In_ BOOL DoubleBuffered);
VOID Ps4OglFboDestroyState(
    _In_opt_ PPS4OGL_FBO_STATE State);
BOOL Ps4OglFboHasObjectReferences(_In_ PPS4OGL_FBO_STATE State);
VOID Ps4OglFboChangeShareGroup(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ PPS4OGL_FBO_SHARE_GROUP Share);

/* Current context hook implemented in ps4ogl.c */
PPS4OGL_FBO_STATE Ps4OglGetCurrentFboState(VOID);
BOOL Ps4OglIsRasterizerDiscardEnabled(VOID);
BOOL Ps4OglIsSampleMaskEnabled(VOID);
BOOL Ps4OglIsFramebufferSrgbEnabled(VOID);
BOOL Ps4OglFboIsSrgbFormat(GLenum InternalFormat);
/* P43D format of a float color image, or PS4_3D_FMT_UNKNOWN when it is stored as BGRA8.
 * TexelWords receives the texel size in 32-bit words for any color or depth image. */
ULONG Ps4OglFboFloatFormat(GLenum InternalFormat, PULONG TexelWords);
ULONG Ps4OglFboEncodeClearSrgb(ULONG Argb, const GLfloat Linear[4]);
ULONGLONG Ps4OglStencilPlaneOffset(ULONG PitchPixels, ULONG Height);

/* Proc lookup for ARB/EXT/Core FBO, RBO, Blit, Mipmap, DrawBuffers */
PROC Ps4OglFboGetProcAddress(
    _In_ LPCSTR ProcName);

/* Active FBO / Texture queries for ps4ogl.c & ps4ogl_gl3.c */
BOOL Ps4OglFboDrawsFrontColor(const struct _PS4OGL_FBO_STATE *State);
BOOL Ps4OglFboDrawsFrontAndBack(const struct _PS4OGL_FBO_STATE *State);
BOOL Ps4OglFboDefaultColorWritesDisabled(const struct _PS4OGL_FBO_STATE *State);
BOOL Ps4OglFboHasExtraDefaultDrawBuffers(const struct _PS4OGL_FBO_STATE *State);
VOID Ps4OglFboDefaultColorTargets(const struct _PS4OGL_FBO_STATE *State, GLuint Slot,
                                 BOOL *Main, BOOL *Front);

VOID Ps4OglFboClearDefaultColor(PPS4OGL_FBO_STATE State, ULONG Argb,
                                const GLfloat Linear[4], const char *Where);

GLuint Ps4OglFboGetDrawBinding(
    _In_ PPS4OGL_FBO_STATE State);
GLuint Ps4OglFboGetReadBinding(
    _In_ PPS4OGL_FBO_STATE State);
GLenum Ps4OglFboCheckFramebufferStatus(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLenum Target);
BOOL Ps4OglFboGetDrawSurface(
    _In_ PPS4OGL_FBO_STATE State,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc);
BOOL Ps4OglFboGetDrawSurfaceAt(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLuint Slot,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc);
BOOL Ps4OglFboGetDrawDepthSurface(
    _In_ PPS4OGL_FBO_STATE State,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc);
GLenum Ps4OglFboGetReadDepthStencilSurface(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLenum Format,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc);
BOOL Ps4OglFboGetReadSurface(
    _In_ PPS4OGL_FBO_STATE State,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc);
VOID Ps4OglFboMarkDrawSurfaceDirty(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring);
VOID Ps4OglFboMarkDrawSurfaceDirtyAt(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLuint Slot,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring);
VOID Ps4OglFboMarkDrawDepthDirty(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring);
VOID Ps4OglFboMarkReadSurfaceUsed(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring);
VOID Ps4OglFboMarkTextureUsed(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _In_ GLenum Target,
    _In_ ULONG BoHandle,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring);
BOOL Ps4OglFboGetBoundTexture2D(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc);
BOOL Ps4OglFboGetBoundTexture(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _In_ GLenum Target,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc,
    _Out_opt_ PPS4OGL_HW_SAMPLER_DESC OutSampler);
GLenum Ps4OglFboResolveFlatTexture(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _In_ GLenum Target,
    _In_ const PS4OGL_HW_SAMPLER_DESC *Sampler,
    _In_ BOOL NativeMip2d,
    _Inout_ PS4_3D_SRV_BINDING *Srv,
    _Inout_ PULONG BoHandle,
    _Out_ PBOOL Incomplete);
BOOL Ps4OglFboGetBufferTexture(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit,
    _Out_ PS4OGL_BUFFER_TEXTURE_VIEW *View);
BOOL Ps4OglFboGetBufferTextureParameter(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLint Level,
    _In_ GLenum Pname,
    _Out_ GLint *Value);
ULONG Ps4OglFboDepthFormatToPs43d(
    _In_ GLenum InternalFormat);

ULONG Ps4OglFboDepthMicrotileIndex(ULONG X, ULONG Y);
GLenum Ps4OglFboClearMaskedStencil(
    PPS4OGL_FBO_STATE State, const PS4OGL_HW_SURFACE_DESC *Surface,
    ULONG Left, ULONG Top, ULONG Right, ULONG Bottom, UCHAR Value, UCHAR Mask);
VOID Ps4OglFboSetActiveTextureUnit(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ ULONG TextureUnit);
ULONG Ps4OglFboGetActiveTextureUnit(
    _In_ PPS4OGL_FBO_STATE State);

/* Hardware FBO Clear & ReadPixels */
BOOL Ps4OglFboPeekDrawPendingClear(
    _In_ PPS4OGL_FBO_STATE State,
    _Out_ PULONG OutClearArgb);
VOID Ps4OglFboClearDrawPendingClear(
    _In_ PPS4OGL_FBO_STATE State);
VOID Ps4OglFboFlushDrawPendingClear(
    _In_ PPS4OGL_FBO_STATE State);
BOOL Ps4OglFboHandleClear(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLbitfield Mask);
BOOL Ps4OglFboHandleReadPixels(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLint X,
    _In_ GLint Y,
    _In_ GLsizei Width,
    _In_ GLsizei Height,
    _In_ GLenum Format,
    _In_ GLenum Type,
    _Out_ GLvoid *Pixels);
BOOL Ps4OglFboHandleGetIntegerv(
    _In_ PPS4OGL_FBO_STATE State,
    _In_ GLenum Pname,
    _Out_ GLint *Params);

/* GL 1.1+ Texture & PixelStore hooks intercepted in Ps4OglProcTable */
void APIENTRY Ps4OglFbo_glGenTextures(GLsizei n, GLuint *textures);
void APIENTRY Ps4OglFbo_glDeleteTextures(GLsizei n, const GLuint *textures);
void APIENTRY Ps4OglFbo_glBindTexture(GLenum target, GLuint texture);
GLboolean APIENTRY Ps4OglFbo_glIsTexture(GLuint texture);
void APIENTRY Ps4OglFbo_glTexImage1D(
    GLenum target, GLint level, GLint internalFormat,
    GLsizei width, GLint border, GLenum format, GLenum type, const GLvoid *pixels);
void APIENTRY Ps4OglFbo_glTexImage2D(
    GLenum target, GLint level, GLint internalFormat,
    GLsizei width, GLsizei height, GLint border,
    GLenum format, GLenum type, const GLvoid *pixels);
void APIENTRY Ps4OglFbo_glTexSubImage1D(
    GLenum target, GLint level, GLint xoffset, GLsizei width,
    GLenum format, GLenum type, const GLvoid *pixels);
void APIENTRY Ps4OglFbo_glTexSubImage2D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset,
    GLsizei width, GLsizei height, GLenum format, GLenum type,
    const GLvoid *pixels);
void APIENTRY Ps4OglFbo_glGetTexImage(
    GLenum target, GLint level, GLenum format, GLenum type, GLvoid *pixels);
void APIENTRY Ps4OglFbo_glCopyTexImage1D(
    GLenum target, GLint level, GLenum internalFormat, GLint x, GLint y, GLsizei width, GLint border);
void APIENTRY Ps4OglFbo_glCopyTexImage2D(
    GLenum target, GLint level, GLenum internalFormat,
    GLint x, GLint y, GLsizei width, GLsizei height, GLint border);
void APIENTRY Ps4OglFbo_glCopyTexSubImage1D(
    GLenum target, GLint level, GLint xoffset, GLint x, GLint y, GLsizei width);
void APIENTRY Ps4OglFbo_glCopyTexSubImage2D(
    GLenum target, GLint level, GLint xoffset, GLint yoffset,
    GLint x, GLint y, GLsizei width, GLsizei height);
void APIENTRY Ps4OglFbo_glTexParameteri(GLenum target, GLenum pname, GLint param);
void APIENTRY Ps4OglFbo_glTexParameterf(GLenum target, GLenum pname, GLfloat param);
void APIENTRY Ps4OglFbo_glTexParameteriv(GLenum target, GLenum pname, const GLint *params);
void APIENTRY Ps4OglFbo_glTexParameterfv(GLenum target, GLenum pname, const GLfloat *params);
void APIENTRY Ps4OglFbo_glGetTexParameteriv(GLenum target, GLenum pname, GLint *params);
void APIENTRY Ps4OglFbo_glGetTexParameterfv(GLenum target, GLenum pname, GLfloat *params);
BOOL Ps4OglFboGetMultisampleTextureParameter(
    PPS4OGL_FBO_STATE State, GLenum Target, GLint Level, GLenum Pname, GLint *Value);
void APIENTRY Ps4OglFbo_glGetTexLevelParameteriv(
    GLenum target, GLint level, GLenum pname, GLint *params);
void APIENTRY Ps4OglFbo_glPixelStorei(GLenum pname, GLint param);
BOOL Ps4OglFboSetDrawBuffer(GLenum Mode);
BOOL Ps4OglFboSetReadBuffer(GLenum Mode);

#ifdef __cplusplus
}
#endif

#endif /* PS4OGL_FBO_H */
