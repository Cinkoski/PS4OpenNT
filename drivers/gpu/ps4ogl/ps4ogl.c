/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Native WGL / OpenGL 1.x + 3.3 ICD backed by Sony PS4
 *              AMD Liverpool/Gladius GFX7 hardware through ps4kmt.
 */

#include <ntstatus.h>
#define WIN32_NO_STATUS
#define WIN32_LEAN_AND_MEAN
#include <stddef.h>
#include <windows.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <d3dkmthk.h>
#include <GL/gl.h>
#include <GL/glext.h>

#include <ps4/ps4gpu_uapi.h>
#include <ps4/ps4gpu_model.h>
#include <ps4/ps4kmt.h>
#include <ps4/ps4_umd_stats.h>

#include "ps4ogl_gl3.h"
#include "ps4ogl_fbo.h"
#include "glsl_gcn.h"

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) ((NTSTATUS)(Status) >= 0)
#endif

typedef GLuint GLdepth;
#define MAX_DEPTH 0xFFFFFFFFu

#ifndef WGL_SWAP_MAIN_PLANE
#define WGL_SWAP_MAIN_PLANE 0x00000001
#endif

#ifndef ERROR_INVALID_VERSION_ARB
#define ERROR_INVALID_VERSION_ARB 0x2095
#endif

#ifndef ERROR_INVALID_PROFILE_ARB
#define ERROR_INVALID_PROFILE_ARB 0x2096
#endif

#ifndef GL_FRAMEBUFFER_SRGB
#define GL_FRAMEBUFFER_SRGB                     0x8DB9
#endif
#ifndef GL_PRIMITIVE_RESTART
#define GL_PRIMITIVE_RESTART                    0x8F9D
#endif
#ifndef GL_DEPTH_CLAMP
#define GL_DEPTH_CLAMP                          0x864F
#endif
#define PS4OGL_CAP_FRAMEBUFFER_SRGB              (1u << 0)
#define PS4OGL_CAP_PRIMITIVE_RESTART             (1u << 1)
#define PS4OGL_CAP_DEPTH_CLAMP                   (1u << 2)
#define PS4OGL_CAP_SEAMLESS_CUBE                 (1u << 3)
#define PS4OGL_CAP_RASTERIZER_DISCARD            (1u << 8)
#define PS4OGL_CAP_SAMPLE_MASK                  (1u << 11)
#ifndef GL_TEXTURE_CUBE_MAP_SEAMLESS
#define GL_TEXTURE_CUBE_MAP_SEAMLESS            0x884F
#endif
#ifndef GL_PROGRAM_POINT_SIZE
#define GL_PROGRAM_POINT_SIZE                   0x8642
#endif
#ifndef GL_MULTISAMPLE
#define GL_MULTISAMPLE                          0x809D
#endif
#ifndef GL_SAMPLE_ALPHA_TO_COVERAGE
#define GL_SAMPLE_ALPHA_TO_COVERAGE             0x809E
#endif
#ifndef GL_SAMPLE_COVERAGE
#define GL_SAMPLE_COVERAGE                      0x80A0
#endif
#ifndef GL_RASTERIZER_DISCARD
#define GL_RASTERIZER_DISCARD                   0x8C89
#endif
#ifndef GL_CLIP_DISTANCE6
#define GL_CLIP_DISTANCE6                       0x3006
#endif
#ifndef GL_CLIP_DISTANCE7
#define GL_CLIP_DISTANCE7                       0x3007
#endif
#ifndef GL_ALIASED_POINT_SIZE_RANGE
#define GL_ALIASED_POINT_SIZE_RANGE             0x846D
#endif
#ifndef GL_SMOOTH_POINT_SIZE_RANGE
#define GL_SMOOTH_POINT_SIZE_RANGE              0x0B12
#endif
#ifndef GL_ALIASED_LINE_WIDTH_RANGE
#define GL_ALIASED_LINE_WIDTH_RANGE             0x846E
#endif
#ifndef GL_SMOOTH_LINE_WIDTH_RANGE
#define GL_SMOOTH_LINE_WIDTH_RANGE              0x0B22
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT       0x84FF
#endif
#ifndef GL_MAX_TEXTURE_LOD_BIAS
#define GL_MAX_TEXTURE_LOD_BIAS                 0x84FD
#endif
#ifndef GL_CONSTANT_COLOR
#define GL_CONSTANT_COLOR                       0x8001
#endif
#ifndef GL_ONE_MINUS_CONSTANT_COLOR
#define GL_ONE_MINUS_CONSTANT_COLOR             0x8002
#endif
#ifndef GL_CONSTANT_ALPHA
#define GL_CONSTANT_ALPHA                       0x8003
#endif
#ifndef GL_ONE_MINUS_CONSTANT_ALPHA
#define GL_ONE_MINUS_CONSTANT_ALPHA             0x8004
#endif
#ifndef GL_FUNC_ADD
#define GL_FUNC_ADD                             0x8006
#endif
#ifndef GL_MIN
#define GL_MIN                                  0x8007
#endif
#ifndef GL_MAX
#define GL_MAX                                  0x8008
#endif
#ifndef GL_FUNC_SUBTRACT
#define GL_FUNC_SUBTRACT                        0x800A
#endif
#ifndef GL_FUNC_REVERSE_SUBTRACT
#define GL_FUNC_REVERSE_SUBTRACT                0x800B
#endif
#ifndef GL_INCR_WRAP
#define GL_INCR_WRAP                            0x8507
#endif
#ifndef GL_DECR_WRAP
#define GL_DECR_WRAP                            0x8508
#endif
#ifndef GL_CLAMP_TO_BORDER
#define GL_CLAMP_TO_BORDER                      0x812D
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE                        0x812F
#endif
#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT                      0x8370
#endif
#ifndef GL_COMPARE_REF_TO_TEXTURE
#define GL_COMPARE_REF_TO_TEXTURE               0x884E
#endif

#define PS4OGL_CONTEXT_SIGNATURE        '4GsP'
#define PS4OGL_ICD_ENTRY_COUNT          336
#define PS4OGL_PIXEL_FORMAT_COUNT       2
/* Match the implemented GL 3.3 contract needed by WineD3D's 3.2 core probe. */
#define PS4OGL_SUPPORTED_MAJOR_VERSION  3
#define PS4OGL_SUPPORTED_MINOR_VERSION  3
#define PS4OGL_HW_CHUNK_MAX_VERTS       63u /* 21 tris <= PS4GPU_GFX3D_MAX_VERTICES (64) */
#define PS4OGL_TARGET_RING_COUNT        3u
#define PS4OGL_VTX_RING_REGIONS         4u
#define PS4OGL_VTX_RING_DEFAULT_BYTES   (4u * 1024u * 1024u)
#define PS4OGL_VTX_RING_FALLBACK_BYTES  (1u * 1024u * 1024u)
#define PS4OGL_VIS_CACHE_TTL_MS         50u
#define PS4OGL_DRAWABLE_CACHE_TTL_MS    50u

/* Verified offsets in dll/opengl/opengl32/glfuncs.h */
#define PS4OGL_IDX_TEX_PARAMETERF               178
#define PS4OGL_IDX_TEX_PARAMETERFV              179
#define PS4OGL_IDX_TEX_PARAMETERI               180
#define PS4OGL_IDX_TEX_PARAMETERIV              181
#define PS4OGL_IDX_TEX_IMAGE_1D                 182
#define PS4OGL_IDX_TEX_IMAGE_2D                 183
#define PS4OGL_IDX_DRAW_BUFFER                  202
#define PS4OGL_IDX_CLEAR                        203
#define PS4OGL_IDX_COLOR_MASK                   210
#define PS4OGL_IDX_DISABLE                      214
#define PS4OGL_IDX_ENABLE                       215
#define PS4OGL_IDX_FINISH                       216
#define PS4OGL_IDX_FLUSH                        217
#define PS4OGL_IDX_BLEND_FUNC                   241
#define PS4OGL_IDX_PIXEL_STOREF                 249
#define PS4OGL_IDX_PIXEL_STOREI                 250
#define PS4OGL_IDX_READ_BUFFER                  254
#define PS4OGL_IDX_READ_PIXELS                  256
#define PS4OGL_IDX_GET_BOOLEANV                 258
#define PS4OGL_IDX_GET_DOUBLEV                  260
#define PS4OGL_IDX_GET_FLOATV                   262
#define PS4OGL_IDX_GET_INTEGERV                 263
#define PS4OGL_IDX_GET_STRING                   275
#define PS4OGL_IDX_GET_TEX_IMAGE                281
#define PS4OGL_IDX_GET_TEX_PARAMETERFV          282
#define PS4OGL_IDX_GET_TEX_PARAMETERIV          283
#define PS4OGL_IDX_GET_TEX_LEVEL_PARAMETERFV    284
#define PS4OGL_IDX_GET_TEX_LEVEL_PARAMETERIV    285
#define PS4OGL_IDX_IS_ENABLED                   286
#define PS4OGL_IDX_BIND_TEXTURE                 307
#define PS4OGL_IDX_DRAW_ARRAYS                  310
#define PS4OGL_IDX_DRAW_ELEMENTS                311
#define PS4OGL_IDX_COPY_TEX_IMAGE_1D            323
#define PS4OGL_IDX_COPY_TEX_IMAGE_2D            324
#define PS4OGL_IDX_COPY_TEX_SUB_IMAGE_1D        325
#define PS4OGL_IDX_COPY_TEX_SUB_IMAGE_2D        326
#define PS4OGL_IDX_DELETE_TEXTURES              327
#define PS4OGL_IDX_GEN_TEXTURES                 328
#define PS4OGL_IDX_IS_TEXTURE                   330
#define PS4OGL_IDX_TEX_SUB_IMAGE_1D             332
#define PS4OGL_IDX_TEX_SUB_IMAGE_2D             333

DECLARE_HANDLE(DHGLRC);

typedef VOID (APIENTRY *PFN_PS4OGL_SET_CURRENT_VALUE)(PVOID Value);
typedef PVOID (APIENTRY *PFN_PS4OGL_GET_CURRENT_VALUE)(VOID);
typedef HGLRC (WINAPI *PFN_WGL_CREATE_CONTEXT)(HDC Hdc);
typedef BOOL (WINAPI *PFN_WGL_SHARE_LISTS)(HGLRC Src, HGLRC Dst);
typedef BOOL (WINAPI *PFN_WGL_DELETE_CONTEXT)(HGLRC Hglrc);

typedef struct _PS4OGL_WGL_PRESENTBUFFERS_CB
{
    UINT Version;
    UINT SyncType;
    LUID AdapterLuid;
    PVOID PrivateData;
    RECT UpdateRect;
} PS4OGL_WGL_PRESENTBUFFERS_CB, *PPS4OGL_WGL_PRESENTBUFFERS_CB;

typedef struct _PS4OGL_WGL_PRESENTBUFFERS
{
    HANDLE hSurface;
    LUID AdapterLuid;
    ULONGLONG PresentToken;
    PVOID PrivateData;
} PS4OGL_WGL_PRESENTBUFFERS, *PPS4OGL_WGL_PRESENTBUFFERS;

typedef BOOL (APIENTRY *PFN_PS4OGL_PRESENT_BUFFERS)(
    HDC Hdc,
    PPS4OGL_WGL_PRESENTBUFFERS_CB CallbackData);
typedef BOOL (APIENTRY *PFN_PS4OGL_GET_ADAPTER_LUID)(
    HDC Hdc,
    LUID *AdapterLuid);

#define PS4OGL_PRESENT_CALL_SIGNATURE 0x50524334u /* '4CRP' */

typedef struct _PS4OGL_PRESENT_CALL_CTX
{
    ULONG Signature;
    struct _PS4OGL_CONTEXT *Context;
    BOOL Front;
    BOOL AllowAsyncRingRotate;
    BOOL ForceSyncPresent;
    ULONG ClientOffsetX;
    ULONG ClientOffsetY;
    BOOL CallbackInvoked;
    BOOL GpuCopyOk;
    BOOL DirectHwOk;
} PS4OGL_PRESENT_CALL_CTX, *PPS4OGL_PRESENT_CALL_CTX;

typedef struct _PS4OGL_PROC_TABLE
{
    DWORD EntryCount;
    PROC Entries[PS4OGL_ICD_ENTRY_COUNT];
} PS4OGL_PROC_TABLE, *PPS4OGL_PROC_TABLE;

typedef struct _PS4OGL_PENDING_ATTRIBS
{
    INT MajorVersion;
    INT MinorVersion;
    BOOL CoreProfile;
    INT Flags;
} PS4OGL_PENDING_ATTRIBS, *PPS4OGL_PENDING_ATTRIBS;

typedef struct _PS4OGL_TARGET_SLOT
{
    ULONG BoHandle;
    BOOL IsVram;
    ULONGLONG LastGfxFence;
    ULONGLONG LastSdmaFence;
    ULONG LastFenceRing;
} PS4OGL_TARGET_SLOT, *PPS4OGL_TARGET_SLOT;

typedef struct _PS4OGL_PENDING_DRAW
{
    BOOL Active;
    BOOL SwRaster;
    BOOL DirectMapped;
    BOOL GpuMvpActive;
    ULONG SavedWriteOffset;
    ULONG ReservedVerts;
    ULONG BatchOffset;
    ULONG DesiredFlags;
    float EffectiveMvp[16];
} PS4OGL_PENDING_DRAW, *PPS4OGL_PENDING_DRAW;

typedef struct _PS4OGL_BUILTIN_PROG
{
    BOOL Tried;
    BOOL Ready;
    GLSL_GCN_PROGRAM_OUT Gcn;
    ULONG ShaderBoHandle;
    ULONG PsCodeOffset;
    ULONG PsBlendCodeOffset;
    ULONG MvpCbOffset;
} PS4OGL_BUILTIN_PROG, *PPS4OGL_BUILTIN_PROG;

#define PS4OGL_SHARED_SIGNATURE 0x53485234u /* '4RHS' */

typedef struct _PS4OGL_SHARED_STATE
{
    ULONG Signature;
    volatile LONG RefCount;
    PPS4KMT_DEVICE KmtDevice;
    PS4GPU_ESCAPE_QUERY_INFO GpuInfo;
    BOOL HasHwGfx3d;
    PPS4OGL_GL3_STATE Gl3State;
    PPS4OGL_FBO_SHARE_GROUP FboShare;
} PS4OGL_SHARED_STATE, *PPS4OGL_SHARED_STATE;

typedef struct _PS4OGL_CONTEXT
{
    ULONG Signature;
    struct _PS4OGL_CONTEXT *NextContext;
    struct _PS4OGL_CONTEXT *PrevContext;
    HDC Hdc;
    HWND Hwnd;
    INT PixelFormat;
    BOOL DoubleBuffered;
    INT MajorVersion;
    INT MinorVersion;
    BOOL CoreProfile;
    INT ContextFlags;
    ULONG Gl3CapMask;
    GLuint PrimitiveRestartIndex;
    BOOL HasIndexedColorMasks;
    UCHAR ExtraColorMasks[PS4OGL_FBO_MAX_COLOR_ATTACH - 1u];
    BOOL HasIndexedBlendEnables;
    ULONG ExtraBlendEnables;

    PS4OGL_NATIVE_STATE Native;
    PPS4OGL_SHARED_STATE SharedState;
    PPS4OGL_GL3_STATE Gl3State;
    PPS4OGL_GL3_INPUT_STATE Gl3Input;
    PPS4OGL_FBO_STATE FboState;

    /* CPU bottom-up 32bpp BGRA (0xAARRGGBB) backbuffer for readback/present. */
    ULONG Width;
    ULONG Height;
    ULONG Stride;
    ULONG *BackBuffer;
    ULONG *FrontColorPixels;
    HDC FrontColorHdc;
    HWND FrontColorWindow;
    BOOL FrontColorOnGpu;
    BOOL FrontColorDirty;
    ULONG FrontColorSlot;

    /* Hardware KMT transport & triple-buffered VRAM/GTT linear render targets */
    PPS4KMT_DEVICE KmtDevice;
    PS4GPU_ESCAPE_QUERY_INFO GpuInfo;
    BOOL HasHwGfx3d;
    PS4OGL_TARGET_SLOT TargetRing[PS4OGL_TARGET_RING_COUNT];
    ULONG TargetRingCount;
    ULONG ActiveTargetSlot;
    BOOL TargetSlotNeedsWait;
    ULONG TargetBoHandle;
    ULONG TargetBoWidth;
    ULONG TargetBoHeight;
    ULONG TargetBoPitchPixels;
    ULONG TargetBoSizeBytes;
    BOOL TargetBoIsVram;
    ULONG DefaultDepthBoHandle;
    ULONG DefaultDepthBoWidth;
    ULONG DefaultDepthBoHeight;
    ULONG DefaultDepthBoPitchPixels;
    ULONG DefaultDepthBoSizeBytes;
    PS4KMT_BO DefaultDepthReplayBo;
    BOOL PendingHwDepthClear;
    BOOL PendingHwStencilClear;
    GLfloat PendingClearDepth;
    GLuint PendingClearStencil;
    ULONG ReadbackGttBoHandle;
    ULONG ReadbackGttBoSizeBytes;

    /* Persistent GTT vertex upload ring (zero-copy user VA when BO_MAP supported) */
    ULONG VertexUploadBoHandle;
    ULONG VertexUploadBoSizeBytes;
    ULONG VertexUploadBoWriteOffset;
    PVOID VertexUploadUserVa;
    ULONGLONG VertexUploadMappedSize;
    ULONGLONG VertexRingRegionFence[PS4OGL_VTX_RING_REGIONS];
    ULONG VertexRingClearedMask;
    BOOL VertexUploadMapUnsupported;
    BOOL Gfx3dDrawBoUnsupported;
    BOOL Gfx3dDrawBoExUnsupported;
    BOOL AsyncPresentUnsupported;

    /* Deferred zero-copy mapped vertex batch */
    BOOL MappedBatchActive;
    ULONG MappedBatchOffset;
    ULONG MappedBatchCount;
    ULONG MappedBatchFlags;
    BOOL MappedBatchUseMvp;
    float MappedBatchMvp[16];

    ULONG *HwReadbackBuf;
    ULONG HwReadbackSizeBytes;

    /* Deferred HW clear + CPU vertex batch state */
    ULONG ClearColorArgb;
    ULONG CurrentColorArgb;
    GLenum BufferMode;
    BOOL PendingHwClear;
    ULONG PendingClearArgb;
    BOOL HwRenderedToBo;
    BOOL DefaultFbFrontDirty;
    BOOL SwDirty;
    ULONGLONG LastHwFence;
    ULONGLONG LastGlSdmaFence;
    BOOL PendingServerSync;
    PS4OGL_SYNC_POINT PendingSyncPoint;
    ULONG HwBatchFlags;
    BOOL HwBatchUseMvp;
    float HwBatchMvp[16];
    BOOL Gl3PendingSwRaster;
    PS4OGL_PENDING_DRAW PendingDraw;

    PS4GPU_VERTEX *HwVerts;
    ULONG HwVertCount;
    ULONG HwVertCapacity;

    /* Cached window-occlusion validation state for direct HW present */
    HWND CachedVisHwnd;
    HWND CachedVisForeground;
    RECT CachedVisClientScreen;
    DWORD CachedVisTickMs;
    BOOL CachedVisUnoccluded;
    BOOL CachedVisValid;

    /* Non-rotating GL_FRONT async present pacing (max 2 frames in flight) */
    ULONGLONG FrontPresentFence[2];
    ULONG FrontPresentNext;

    /* Drawable size refresh cache (avoids per-draw Win32k WindowFromDC+GetClientRect) */
    HDC CachedDrawableHdc;
    DWORD CachedDrawableTickMs;
    BOOL CachedDrawableValid;
    HDC ReadHdc;

    /* DWM GPU shared-surface presentation state (zero-CPU-readback compositing) */
    BOOL DwmGpuSurfacePresented;
    HWND DwmGpuSurfaceHwnd;
    ULONG DwmGpuSurfaceW;
    ULONG DwmGpuSurfaceH;
    ULONGLONG DwmDropFence;

    /* Lazily compiled built-in GCN 1.1 shaders (GL1 & WineD3D FFP/blitter WDDM fast paths) */
    PS4OGL_BUILTIN_PROG BuiltinColorClip;
    PS4OGL_BUILTIN_PROG BuiltinColorMvp;
    PS4OGL_BUILTIN_PROG BuiltinTexMvp;
    PS4OGL_BUILTIN_PROG BuiltinConvert;

    /* Runtime telemetry counters */
    ULONGLONG HwDrawCalls;
    ULONGLONG HwTriangles;
    ULONGLONG SwTriangles;
} PS4OGL_CONTEXT, *PPS4OGL_CONTEXT;

static VOID
Ps4OglUnsupportedDispatch(
    _In_ LPCSTR Where)
{
    Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(), GL_INVALID_OPERATION, Where);
}

#define USE_GL_FUNC(Name, Prototype, Arguments, Offset, Stack) \
    static void APIENTRY Ps4OglUnsupported##Name Prototype \
    { Ps4OglUnsupportedDispatch("gl" #Name); }
#define USE_GL_FUNC_RET(Name, ReturnType, Prototype, Arguments, Offset, Stack) \
    static ReturnType APIENTRY Ps4OglUnsupported##Name Prototype \
    { Ps4OglUnsupportedDispatch("gl" #Name); return (ReturnType)0; }
#include "glfuncs.h"
#undef USE_GL_FUNC_RET
#undef USE_GL_FUNC

static const PROC Ps4OglNativeDispatchEntries[] =
{
#define USE_GL_FUNC(Name, Prototype, Arguments, Offset, Stack) \
    (PROC)Ps4OglUnsupported##Name,
#define USE_GL_FUNC_RET(Name, ReturnType, Prototype, Arguments, Offset, Stack) \
    (PROC)Ps4OglUnsupported##Name,
#include "glfuncs.h"
#undef USE_GL_FUNC_RET
#undef USE_GL_FUNC
};

C_ASSERT(RTL_NUMBER_OF(Ps4OglNativeDispatchEntries) == PS4OGL_ICD_ENTRY_COUNT);
C_ASSERT(GLSL_GCN_DRAW_PS_TBL_FROM_VS_DW * sizeof(ULONG) == 0x300UL &&
         GLSL_GCN_DRAW_PS_TBL_FROM_VS_DW * sizeof(ULONG) >= PS4_3D_VS_TBL_SIZE);
C_ASSERT(GLSL_GCN_MAX_SAMPLERS <= PS4_3D_MAX_PS_SRVS);
C_ASSERT(GLSL_GCN_MAX_DRAW_SAMPLERS <= PS4_3D_MAX_PS_SAMPLERS);
C_ASSERT(GLSL_GCN_MAX_FRAG_OUTPUTS == PS4OGL_FBO_MAX_COLOR_ATTACH);
C_ASSERT(PS4GPU_MRT_MAX_TARGETS == PS4OGL_FBO_MAX_COLOR_ATTACH);

static PS4OGL_PROC_TABLE Ps4OglProcTable;
static PS4OGL_PROC_TABLE Ps4OglCoreProcTable;
static PFN_PS4OGL_SET_CURRENT_VALUE Ps4OglSetCurrentValue = NULL;
static PFN_PS4OGL_GET_CURRENT_VALUE Ps4OglGetCurrentValue = NULL;
static PFN_PS4OGL_PRESENT_BUFFERS Ps4OglPresentBuffersCb = NULL;
static PFN_PS4OGL_GET_ADAPTER_LUID Ps4OglGetAdapterLuidCb = NULL;
static DWORD Ps4OglTlsPendingAttribs = TLS_OUT_OF_INDEXES;
static DWORD Ps4OglTlsCurrentContext = TLS_OUT_OF_INDEXES;
static CRITICAL_SECTION Ps4OglContextListLock;
static BOOL Ps4OglContextListLockInit = FALSE;
static PPS4OGL_CONTEXT Ps4OglContextListHead = NULL;

static const LPCSTR Ps4OglExtensionList[] =
{
    "GL_ARB_framebuffer_object",
    "GL_EXT_framebuffer_object",
    "GL_EXT_framebuffer_blit",
    "GL_EXT_packed_depth_stencil",
    "GL_ARB_pixel_buffer_object",
    "GL_EXT_pixel_buffer_object",
    "GL_ARB_vertex_buffer_object",
    "GL_ARB_vertex_array_object",
    "GL_ARB_vertex_array_bgra",
    "GL_ARB_half_float_vertex",
    "GL_ARB_half_float_pixel",
    "GL_ARB_texture_float",
    "GL_ARB_texture_rg",
    "GL_ARB_texture_non_power_of_two",
    "GL_ARB_texture_border_clamp",
    "GL_ARB_texture_swizzle",
    "GL_ARB_texture_storage",
    "GL_ARB_sampler_objects",
    "GL_ARB_uniform_buffer_object",
    "GL_ARB_sync",
    "GL_ARB_map_buffer_range",
    "GL_ARB_copy_buffer",
    "GL_ARB_draw_elements_base_vertex",
    "GL_ARB_instanced_arrays",
    "GL_ARB_draw_instanced",
    "GL_ARB_draw_buffers",
    "GL_ARB_color_buffer_float",
    "GL_ARB_shader_objects",
    "GL_ARB_vertex_shader",
    "GL_ARB_fragment_shader",
    "GL_ARB_shading_language_100",
    "GL_ARB_multitexture",
    "GL_ARB_seamless_cube_map",
    "GL_ARB_depth_clamp",
    "GL_ARB_fragment_coord_conventions",
    "GL_ARB_explicit_attrib_location",
    "GL_ARB_framebuffer_sRGB",
    "GL_EXT_framebuffer_sRGB",
    "GL_EXT_texture_sRGB",
    "GL_EXT_bgra",
    "GL_EXT_blend_func_separate",
    "GL_EXT_blend_equation_separate",
    "GL_EXT_blend_color",
    "GL_EXT_blend_minmax",
    "GL_EXT_stencil_two_side",
    "GL_EXT_texture_edge_clamp",
    "GL_EXT_texture_filter_anisotropic",
    "GL_EXT_draw_range_elements",
    "GL_EXT_vertex_array",
    NULL
};

static const CHAR Ps4OglExtensionsString[] =
    "GL_ARB_framebuffer_object "
    "GL_EXT_framebuffer_object "
    "GL_EXT_framebuffer_blit "
    "GL_EXT_packed_depth_stencil "
    "GL_ARB_pixel_buffer_object "
    "GL_EXT_pixel_buffer_object "
    "GL_ARB_vertex_buffer_object "
    "GL_ARB_vertex_array_object "
    "GL_ARB_vertex_array_bgra "
    "GL_ARB_half_float_vertex "
    "GL_ARB_half_float_pixel "
    "GL_ARB_texture_float "
    "GL_ARB_texture_rg "
    "GL_ARB_texture_non_power_of_two "
    "GL_ARB_texture_border_clamp "
    "GL_ARB_texture_swizzle "
    "GL_ARB_texture_storage "
    "GL_ARB_sampler_objects "
    "GL_ARB_uniform_buffer_object "
    "GL_ARB_sync "
    "GL_ARB_map_buffer_range "
    "GL_ARB_copy_buffer "
    "GL_ARB_draw_elements_base_vertex "
    "GL_ARB_instanced_arrays "
    "GL_ARB_draw_instanced "
    "GL_ARB_draw_buffers "
    "GL_ARB_color_buffer_float "
    "GL_ARB_shader_objects "
    "GL_ARB_vertex_shader "
    "GL_ARB_fragment_shader "
    "GL_ARB_shading_language_100 "
    "GL_ARB_multitexture "
    "GL_ARB_seamless_cube_map "
    "GL_ARB_depth_clamp "
    "GL_ARB_fragment_coord_conventions "
    "GL_ARB_explicit_attrib_location "
    "GL_ARB_framebuffer_sRGB "
    "GL_EXT_framebuffer_sRGB "
    "GL_EXT_texture_sRGB "
    "GL_EXT_bgra "
    "GL_EXT_blend_func_separate "
    "GL_EXT_blend_equation_separate "
    "GL_EXT_blend_color "
    "GL_EXT_blend_minmax "
    "GL_EXT_stencil_two_side "
    "GL_EXT_texture_edge_clamp "
    "GL_EXT_texture_filter_anisotropic "
    "GL_EXT_draw_range_elements "
    "GL_EXT_vertex_array";

static const CHAR Ps4OglWglExtensionsString[] =
    "WGL_ARB_extensions_string "
    "WGL_EXT_extensions_string "
    "WGL_ARB_create_context "
    "WGL_ARB_create_context_profile "
    "WGL_ARB_pixel_format "
    "WGL_ARB_make_current_read "
    "WGL_ARB_pbuffer "
    "WGL_EXT_swap_control";

static BOOL Ps4OglFlushHwBatch(_Inout_ PPS4OGL_CONTEXT Context, _In_ BOOL WaitIdle);
static VOID Ps4OglSyncHwToBackBuffer(_Inout_ PPS4OGL_CONTEXT Context);
static BOOL Ps4OglIsFrontDrawBuffer(_In_ const PS4OGL_CONTEXT *Context);
static BOOL Ps4OglSatisfyQueuedSync(_Inout_ PPS4OGL_CONTEXT Context);

static __inline ULONG
Ps4OglPackArgb(
    _In_ GLubyte R,
    _In_ GLubyte G,
    _In_ GLubyte B,
    _In_ GLubyte A)
{
    return ((ULONG)A << 24) | ((ULONG)R << 16) | ((ULONG)G << 8) | (ULONG)B;
}

static __inline UCHAR
Ps4OglFloatToByte(
    _In_ float V)
{
    int I;
    if (V <= 0.0f)
        return 0;
    if (V >= 1.0f)
        return 255;
    I = (int)(V * 255.0f + 0.5f);
    if (I < 0)
        I = 0;
    if (I > 255)
        I = 255;
    return (UCHAR)I;
}

static __inline float
Ps4OglMinF(_In_ float A, _In_ float B)
{
    return (A < B) ? A : B;
}

static __inline float
Ps4OglMaxF(_In_ float A, _In_ float B)
{
    return (A > B) ? A : B;
}

static PPS4OGL_CONTEXT
Ps4OglValidateContext(
    _In_opt_ DHGLRC Handle)
{
    PPS4OGL_CONTEXT Context = (PPS4OGL_CONTEXT)Handle;
    if (Context == NULL || Context->Signature != PS4OGL_CONTEXT_SIGNATURE)
        return NULL;
    return Context;
}

static PPS4OGL_CONTEXT
Ps4OglCurrentContext(VOID)
{
    PPS4OGL_CONTEXT Context = NULL;
    if (Ps4OglGetCurrentValue != NULL)
        Context = Ps4OglValidateContext((DHGLRC)Ps4OglGetCurrentValue());
    if (Context == NULL && Ps4OglTlsCurrentContext != TLS_OUT_OF_INDEXES)
        Context = Ps4OglValidateContext((DHGLRC)TlsGetValue(Ps4OglTlsCurrentContext));
    return Context;
}

PPS4OGL_NATIVE_STATE
Ps4OglGetCurrentNativeState(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    return Context != NULL ? &Context->Native : NULL;
}

static VOID
Ps4OglSetCurrentContextPtr(
    _In_opt_ PPS4OGL_CONTEXT Context)
{
    if (Ps4OglSetCurrentValue != NULL)
        Ps4OglSetCurrentValue(Context);
    if (Ps4OglTlsCurrentContext != TLS_OUT_OF_INDEXES)
        TlsSetValue(Ps4OglTlsCurrentContext, Context);
}

static const WCHAR Ps4OglSwapIntervalProperty[] = L"LiberNT.PS4OGL.SwapInterval";

static int
Ps4OglGetDrawableSwapInterval(HWND Hwnd)
{
    if (Hwnd == NULL)
        return 0;
    return GetPropW(Hwnd, Ps4OglSwapIntervalProperty) == (HANDLE)(ULONG_PTR)1u ? 0 : 1;
}

static VOID
Ps4OglGetDrawableSize(
    _In_opt_ HDC Hdc,
    _Out_ ULONG *OutWidth,
    _Out_ ULONG *OutHeight)
{
    HWND Hwnd;
    RECT Rect;
    ULONG W = 1;
    ULONG H = 1;

    if (Hdc != NULL)
    {
        Hwnd = WindowFromDC(Hdc);
        if (Hwnd != NULL && GetClientRect(Hwnd, &Rect))
        {
            if (Rect.right > Rect.left)
                W = (ULONG)(Rect.right - Rect.left);
            if (Rect.bottom > Rect.top)
                H = (ULONG)(Rect.bottom - Rect.top);
        }
        else
        {
            HBITMAP Bmp = (HBITMAP)GetCurrentObject(Hdc, OBJ_BITMAP);
            BITMAP Info;
            if (Bmp != NULL && GetObjectW(Bmp, sizeof(Info), &Info) == sizeof(Info))
            {
                if (Info.bmWidth > 0)
                    W = (ULONG)Info.bmWidth;
                if (Info.bmHeight > 0)
                    H = (ULONG)Info.bmHeight;
            }
        }
    }

    if (W == 0) W = 1;
    if (H == 0) H = 1;
    if (W > 4096) W = 4096;
    if (H > 4096) H = 4096;
    *OutWidth = W;
    *OutHeight = H;
}

static VOID
Ps4OglRegisterContext(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    if (Context == NULL || !Ps4OglContextListLockInit)
        return;

    EnterCriticalSection(&Ps4OglContextListLock);
    Context->PrevContext = NULL;
    Context->NextContext = Ps4OglContextListHead;
    if (Ps4OglContextListHead != NULL)
        Ps4OglContextListHead->PrevContext = Context;
    Ps4OglContextListHead = Context;
    LeaveCriticalSection(&Ps4OglContextListLock);
}

static VOID
Ps4OglUnregisterContext(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    if (Context == NULL || !Ps4OglContextListLockInit)
        return;

    EnterCriticalSection(&Ps4OglContextListLock);
    if (Context->PrevContext != NULL)
        Context->PrevContext->NextContext = Context->NextContext;
    else if (Ps4OglContextListHead == Context)
        Ps4OglContextListHead = Context->NextContext;
    if (Context->NextContext != NULL)
        Context->NextContext->PrevContext = Context->PrevContext;
    Context->PrevContext = NULL;
    Context->NextContext = NULL;
    LeaveCriticalSection(&Ps4OglContextListLock);
}

static BOOL
Ps4OglContextMatchesSwapTarget(
    _In_ const PS4OGL_CONTEXT *Context,
    _In_ HDC Hdc,
    _In_opt_ HWND TargetHwnd)
{
    if (Context == NULL || Context->Signature != PS4OGL_CONTEXT_SIGNATURE)
        return FALSE;
    if (Context->Hdc == Hdc)
        return TRUE;
    if (TargetHwnd != NULL)
    {
        if (Context->Hwnd == TargetHwnd)
            return TRUE;
        if (Context->Hdc != NULL && WindowFromDC(Context->Hdc) == TargetHwnd)
            return TRUE;
    }
    return FALSE;
}

static PPS4OGL_CONTEXT
Ps4OglFindContextForSwap(
    _In_ HDC Hdc)
{
    HWND TargetHwnd = WindowFromDC(Hdc);
    PPS4OGL_CONTEXT Current = Ps4OglCurrentContext();
    PPS4OGL_CONTEXT Found = NULL;
    PPS4OGL_CONTEXT Node;

    if (Current != NULL && Ps4OglContextMatchesSwapTarget(Current, Hdc, TargetHwnd))
        return Current;

    if (!Ps4OglContextListLockInit)
        return NULL;

    EnterCriticalSection(&Ps4OglContextListLock);
    for (Node = Ps4OglContextListHead; Node != NULL; Node = Node->NextContext)
    {
        if (Node->Signature == PS4OGL_CONTEXT_SIGNATURE && Node->Hdc == Hdc)
        {
            Found = Node;
            break;
        }
    }
    if (Found == NULL && TargetHwnd != NULL)
    {
        for (Node = Ps4OglContextListHead; Node != NULL; Node = Node->NextContext)
        {
            if (Ps4OglContextMatchesSwapTarget(Node, Hdc, TargetHwnd))
            {
                Found = Node;
                break;
            }
        }
    }
    LeaveCriticalSection(&Ps4OglContextListLock);

    return Found;
}

static BOOL
Ps4OglFlushHwBatch(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ BOOL WaitIdle);

static VOID
Ps4OglOnGfxFenceCompleted(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONGLONG CompletedFence)
{
    ULONG I;

    if (CompletedFence == 0)
        return;

    if (Context->LastHwFence != 0 && Context->LastHwFence <= CompletedFence)
        Context->LastHwFence = 0;

    for (I = 0; I < Context->TargetRingCount; I++)
    {
        if (Context->TargetRing[I].LastGfxFence != 0 &&
            Context->TargetRing[I].LastGfxFence <= CompletedFence)
        {
            Context->TargetRing[I].LastGfxFence = 0;
            if (Context->TargetRing[I].LastSdmaFence == 0)
                Context->TargetRing[I].LastFenceRing = 0;
            else if (Context->TargetRing[I].LastFenceRing == PS4GPU_RING_GFX)
                Context->TargetRing[I].LastFenceRing = PS4GPU_RING_SDMA0;
        }
    }

    for (I = 0; I < PS4OGL_VTX_RING_REGIONS; I++)
    {
        if (Context->VertexRingRegionFence[I] != 0 &&
            Context->VertexRingRegionFence[I] <= CompletedFence)
        {
            Context->VertexRingRegionFence[I] = 0;
        }
    }
}

static LONG
Ps4OglTimedWaitFence(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG Ring,
    _In_ ULONGLONG Fence,
    _In_ ULONG TimeoutMs,
    _Out_opt_ PULONGLONG Completed)
{
    const LONGLONG Started = Ps4UmdStatsLockBegin();
    const LONG Status = Ps4KmtWaitFence(Device, Ring, Fence, TimeoutMs, Completed);

    Ps4UmdStatsLockEnd(Started);
    return Status;
}

static VOID
Ps4OglWaitFrontPresentFences(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    ULONG I;
    ULONGLONG MaxFence = 0ULL;

    if (Context == NULL)
        return;

    for (I = 0; I < 2u; I++)
    {
        if (Context->FrontPresentFence[I] > MaxFence)
            MaxFence = Context->FrontPresentFence[I];
        Context->FrontPresentFence[I] = 0ULL;
    }
    Context->FrontPresentNext = 0u;

    if (MaxFence != 0ULL && Context->KmtDevice != NULL)
        Ps4OglTimedWaitFence(Context->KmtDevice, PS4GPU_RING_SDMA0, MaxFence, 2000u, NULL);
}

static VOID
Ps4OglOnGfxIdle(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    ULONG I;

    Context->LastHwFence = 0;
    Context->DwmDropFence = 0;
    for (I = 0; I < Context->TargetRingCount; I++)
    {
        Context->TargetRing[I].LastGfxFence = 0;
        if (Context->TargetRing[I].LastSdmaFence == 0)
            Context->TargetRing[I].LastFenceRing = 0;
        else if (Context->TargetRing[I].LastFenceRing == PS4GPU_RING_GFX)
            Context->TargetRing[I].LastFenceRing = PS4GPU_RING_SDMA0;
    }
    for (I = 0; I < PS4OGL_VTX_RING_REGIONS; I++)
        Context->VertexRingRegionFence[I] = 0;
    Context->VertexRingClearedMask = (1u << PS4OGL_VTX_RING_REGIONS) - 1u;
    if (!Context->MappedBatchActive)
        Context->VertexUploadBoWriteOffset = 0;
}

static VOID
Ps4OglWaitTargetSlotReady(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG SlotIndex)
{
    PPS4OGL_TARGET_SLOT Slot;

    if (Context == NULL || Context->KmtDevice == NULL ||
        SlotIndex >= Context->TargetRingCount)
    {
        if (Context != NULL && SlotIndex == Context->ActiveTargetSlot)
            Context->TargetSlotNeedsWait = FALSE;
        return;
    }

    Slot = &Context->TargetRing[SlotIndex];
    if (Slot->LastFenceRing == PS4GPU_RING_GFX && Slot->LastGfxFence != 0)
    {
        /* GFX ran after any earlier sDMA on this slot (ordered on GPU via WAIT_REG_MEM). */
        ULONGLONG WaitFence = Slot->LastGfxFence;
        ULONGLONG Completed = 0;
        LONG Status = Ps4OglTimedWaitFence(Context->KmtDevice,
                                           PS4GPU_RING_GFX,
                                           WaitFence,
                                           2000,
                                           &Completed);
        if (NT_SUCCESS(Status) || Completed >= WaitFence)
        {
            if (Completed < WaitFence)
                Completed = WaitFence;
            Slot->LastGfxFence = 0;
            Slot->LastSdmaFence = 0;
            Slot->LastFenceRing = 0;
            Ps4OglOnGfxFenceCompleted(Context, Completed);
            if (SlotIndex == Context->ActiveTargetSlot)
                Context->TargetSlotNeedsWait = FALSE;
        }
        else if (Completed > 0ULL)
        {
            Ps4OglOnGfxFenceCompleted(Context, Completed);
        }
    }
    else if (Slot->LastSdmaFence != 0)
    {
        /* sDMA ran after any earlier GFX on this slot (ordered on GPU via POLL_REG_MEM). */
        ULONGLONG SavedGfxFence = Slot->LastGfxFence;
        LONG Status = Ps4OglTimedWaitFence(Context->KmtDevice,
                                           PS4GPU_RING_SDMA0,
                                           Slot->LastSdmaFence,
                                           2000,
                                           NULL);
        if (NT_SUCCESS(Status))
        {
            Slot->LastSdmaFence = 0;
            Slot->LastGfxFence = 0;
            Slot->LastFenceRing = 0;
            if (SavedGfxFence != 0)
                Ps4OglOnGfxFenceCompleted(Context, SavedGfxFence);
            if (SlotIndex == Context->ActiveTargetSlot)
                Context->TargetSlotNeedsWait = FALSE;
        }
    }
    else if (Slot->LastGfxFence != 0)
    {
        ULONGLONG WaitFence = Slot->LastGfxFence;
        ULONGLONG Completed = 0;
        LONG Status = Ps4OglTimedWaitFence(Context->KmtDevice,
                                           PS4GPU_RING_GFX,
                                           WaitFence,
                                           2000,
                                           &Completed);
        if (NT_SUCCESS(Status) || Completed >= WaitFence)
        {
            if (Completed < WaitFence)
                Completed = WaitFence;
            Slot->LastGfxFence = 0;
            Slot->LastFenceRing = 0;
            Ps4OglOnGfxFenceCompleted(Context, Completed);
            if (SlotIndex == Context->ActiveTargetSlot)
                Context->TargetSlotNeedsWait = FALSE;
        }
        else if (Completed > 0ULL)
        {
            Ps4OglOnGfxFenceCompleted(Context, Completed);
        }
    }
    else
    {
        Slot->LastFenceRing = 0;
        if (SlotIndex == Context->ActiveTargetSlot)
            Context->TargetSlotNeedsWait = FALSE;
    }
}

static BOOL
Ps4OglWaitVertexRingRange(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG Offset,
    _In_ ULONG Bytes)
{
    ULONG RegionSize;
    ULONG StartReg;
    ULONG EndReg;
    ULONG Reg;
    ULONGLONG MaxFence = 0;

    if (Context->VertexUploadBoSizeBytes == 0 || Bytes == 0)
        return TRUE;

    RegionSize = Context->VertexUploadBoSizeBytes / PS4OGL_VTX_RING_REGIONS;
    if (RegionSize == 0)
        RegionSize = Context->VertexUploadBoSizeBytes;

    StartReg = Offset / RegionSize;
    EndReg = (Offset + Bytes - 1u) / RegionSize;
    if (StartReg >= PS4OGL_VTX_RING_REGIONS)
        StartReg = PS4OGL_VTX_RING_REGIONS - 1u;
    if (EndReg >= PS4OGL_VTX_RING_REGIONS)
        EndReg = PS4OGL_VTX_RING_REGIONS - 1u;

    for (Reg = StartReg; Reg <= EndReg; Reg++)
    {
        if ((Context->VertexRingClearedMask & (1u << Reg)) == 0)
        {
            if (Context->VertexRingRegionFence[Reg] > MaxFence)
                MaxFence = Context->VertexRingRegionFence[Reg];
        }
    }

    if (MaxFence != 0)
    {
        ULONGLONG Completed = 0;
        LONG Status = Ps4OglTimedWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, MaxFence, 2000, &Completed);

        if (!NT_SUCCESS(Status) && Completed < MaxFence)
        {
            OutputDebugStringA("ps4ogl: vertex upload ring wait failed\n");
            return FALSE;
        }
        if (Completed < MaxFence)
            Completed = MaxFence;
        Ps4OglOnGfxFenceCompleted(Context, Completed);
    }

    for (Reg = StartReg; Reg <= EndReg; Reg++)
    {
        if ((Context->VertexRingClearedMask & (1u << Reg)) == 0)
        {
            Context->VertexRingRegionFence[Reg] = 0;
            Context->VertexRingClearedMask |= (1u << Reg);
        }
    }
    return TRUE;
}

static BOOL
Ps4OglAllocVertexRingSpace(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG Bytes,
    _In_ ULONG Align,
    _Out_ PULONG OutOffset)
{
    ULONG AllocOffset;

    if (Align < 64u)
        Align = 64u;

    AllocOffset = (Context->VertexUploadBoWriteOffset + (Align - 1u)) & ~(Align - 1u);
    if (AllocOffset + Bytes > Context->VertexUploadBoSizeBytes)
    {
        AllocOffset = 0;
        Context->VertexRingClearedMask = 0;
    }

    if (!Ps4OglWaitVertexRingRange(Context, AllocOffset, Bytes))
        return FALSE;
    *OutOffset = AllocOffset;
    return TRUE;
}

static VOID
Ps4OglMarkVertexRingRangeFence(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG Offset,
    _In_ ULONG Bytes,
    _In_ ULONGLONG Fence)
{
    ULONG RegionSize;
    ULONG StartReg;
    ULONG EndReg;
    ULONG Reg;

    if (Fence == 0 || Context->VertexUploadBoSizeBytes == 0 || Bytes == 0)
        return;

    RegionSize = Context->VertexUploadBoSizeBytes / PS4OGL_VTX_RING_REGIONS;
    if (RegionSize == 0)
        RegionSize = Context->VertexUploadBoSizeBytes;

    StartReg = Offset / RegionSize;
    EndReg = (Offset + Bytes - 1u) / RegionSize;
    if (StartReg >= PS4OGL_VTX_RING_REGIONS)
        StartReg = PS4OGL_VTX_RING_REGIONS - 1u;
    if (EndReg >= PS4OGL_VTX_RING_REGIONS)
        EndReg = PS4OGL_VTX_RING_REGIONS - 1u;

    for (Reg = StartReg; Reg <= EndReg; Reg++)
    {
        if (Fence > Context->VertexRingRegionFence[Reg])
            Context->VertexRingRegionFence[Reg] = Fence;
    }
}

static VOID
Ps4OglDestroyTargetBo(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    ULONG I;

    if (Context->KmtDevice != NULL)
    {
        Ps4OglWaitFrontPresentFences(Context);

        for (I = 0; I < Context->TargetRingCount && I < PS4OGL_TARGET_RING_COUNT; I++)
            Ps4OglWaitTargetSlotReady(Context, I);

        if (Context->LastHwFence != 0)
        {
            Ps4OglTimedWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, Context->LastHwFence, 2000, NULL);
            Ps4OglOnGfxIdle(Context);
        }

        if (Context->ReadbackGttBoHandle != 0)
            Ps4KmtBoDestroy(Context->KmtDevice, Context->ReadbackGttBoHandle);

        if (Context->DefaultDepthBoHandle != 0)
            Ps4KmtBoDestroy(Context->KmtDevice, Context->DefaultDepthBoHandle);
        if (Context->DefaultDepthReplayBo.Handle != 0)
            Ps4KmtBoDestroy(Context->KmtDevice, Context->DefaultDepthReplayBo.Handle);

        for (I = 0; I < PS4OGL_TARGET_RING_COUNT; I++)
        {
            if (Context->TargetRing[I].BoHandle != 0)
                Ps4KmtBoDestroy(Context->KmtDevice, Context->TargetRing[I].BoHandle);
        }
    }

    Context->ReadbackGttBoHandle = 0;
    Context->ReadbackGttBoSizeBytes = 0;
    Context->DefaultDepthBoHandle = 0;
    Context->DefaultDepthBoWidth = 0;
    Context->DefaultDepthBoHeight = 0;
    Context->DefaultDepthBoPitchPixels = 0;
    Context->DefaultDepthBoSizeBytes = 0;
    ZeroMemory(&Context->DefaultDepthReplayBo, sizeof(Context->DefaultDepthReplayBo));
    Context->PendingHwDepthClear = FALSE;
    Context->PendingHwStencilClear = FALSE;
    if (Context->FrontColorOnGpu)
    {
        Context->FrontColorHdc = NULL;
        Context->FrontColorOnGpu = FALSE;
    }
    Context->FrontColorDirty = FALSE;
    ZeroMemory(Context->TargetRing, sizeof(Context->TargetRing));
    Context->TargetRingCount = 0;
    Context->ActiveTargetSlot = 0;
    Context->TargetSlotNeedsWait = FALSE;
    Context->TargetBoHandle = 0;
    Context->TargetBoWidth = 0;
    Context->TargetBoHeight = 0;
    Context->TargetBoPitchPixels = 0;
    Context->TargetBoSizeBytes = 0;
    Context->TargetBoIsVram = FALSE;
    Context->HwRenderedToBo = FALSE;
    Context->LastHwFence = 0;
    Context->DwmDropFence = 0;
    Context->CachedVisValid = FALSE;
}

static VOID
Ps4OglDestroyVertexUploadBo(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    ULONGLONG MaxFence = Context->LastHwFence;
    ULONG I;

    for (I = 0; I < PS4OGL_VTX_RING_REGIONS; I++)
    {
        if (Context->VertexRingRegionFence[I] > MaxFence)
            MaxFence = Context->VertexRingRegionFence[I];
    }

    if (Context->KmtDevice != NULL && MaxFence != 0)
    {
        Ps4OglTimedWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, MaxFence, 2000, NULL);
        Ps4OglOnGfxIdle(Context);
    }

    if (Context->KmtDevice != NULL && Context->VertexUploadBoHandle != 0)
    {
        if (Context->VertexUploadUserVa != NULL)
            Ps4KmtBoUnmap(Context->KmtDevice, Context->VertexUploadBoHandle);
        Ps4KmtBoDestroy(Context->KmtDevice, Context->VertexUploadBoHandle);
    }

    Context->VertexUploadBoHandle = 0;
    Context->VertexUploadBoSizeBytes = 0;
    Context->VertexUploadBoWriteOffset = 0;
    Context->VertexUploadUserVa = NULL;
    Context->VertexUploadMappedSize = 0;
    ZeroMemory(Context->VertexRingRegionFence, sizeof(Context->VertexRingRegionFence));
    Context->VertexRingClearedMask = (1u << PS4OGL_VTX_RING_REGIONS) - 1u;
    Context->MappedBatchActive = FALSE;
    Context->MappedBatchOffset = 0;
    Context->MappedBatchCount = 0;
    Context->MappedBatchUseMvp = FALSE;
}

static BOOL
Ps4OglEnsureVertexUploadBo(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG RequiredBytes)
{
    ULONG MaxBoBytes = PS4GPU_GFX3D_MAX_BO_VERTICES * (ULONG)sizeof(PS4GPU_VERTEX) +
                       PS4_3D_MAX_PS_SRVS * PS4OGL_MAX_TEXTURE_BUFFER_SIZE * 16u;
    ULONG AllocBytes;
    PS4KMT_BO Bo;
    LONG Status;

    if (!Context->HasHwGfx3d || Context->KmtDevice == NULL || RequiredBytes == 0 ||
        RequiredBytes > MaxBoBytes)
    {
        return FALSE;
    }

    if (Context->VertexUploadBoHandle != 0 &&
        Context->VertexUploadBoSizeBytes >= RequiredBytes)
    {
        return TRUE;
    }

    if (Context->MappedBatchActive)
        Ps4OglFlushHwBatch(Context, TRUE);

    Ps4OglDestroyVertexUploadBo(Context);

    AllocBytes = PS4OGL_VTX_RING_DEFAULT_BYTES;
    if (RequiredBytes > AllocBytes)
        AllocBytes = (RequiredBytes + 65535u) & ~65535u;

    ZeroMemory(&Bo, sizeof(Bo));
    Status = Ps4KmtBoCreate(Context->KmtDevice,
                            AllocBytes,
                            4096u,
                            PS4GPU_BO_DOMAIN_GTT,
                            PS4GPU_BO_FLAG_CPU_ACCESS,
                            &Bo);
    if (!NT_SUCCESS(Status) || Bo.Handle == 0)
    {
        AllocBytes = PS4OGL_VTX_RING_FALLBACK_BYTES;
        if (RequiredBytes > AllocBytes)
            AllocBytes = (RequiredBytes + 65535u) & ~65535u;
        ZeroMemory(&Bo, sizeof(Bo));
        Status = Ps4KmtBoCreate(Context->KmtDevice,
                                AllocBytes,
                                4096u,
                                PS4GPU_BO_DOMAIN_GTT,
                                PS4GPU_BO_FLAG_CPU_ACCESS,
                                &Bo);
        if (!NT_SUCCESS(Status) || Bo.Handle == 0)
        {
            AllocBytes = (RequiredBytes + 65535u) & ~65535u;
            if (AllocBytes < 256u * 1024u)
                AllocBytes = 256u * 1024u;
            ZeroMemory(&Bo, sizeof(Bo));
            Status = Ps4KmtBoCreate(Context->KmtDevice,
                                    AllocBytes,
                                    4096u,
                                    PS4GPU_BO_DOMAIN_GTT,
                                    PS4GPU_BO_FLAG_CPU_ACCESS,
                                    &Bo);
            if (!NT_SUCCESS(Status) || Bo.Handle == 0)
                return FALSE;
        }
    }

    Context->VertexUploadBoHandle = Bo.Handle;
    Context->VertexUploadBoSizeBytes = AllocBytes;
    Context->VertexUploadBoWriteOffset = 0;
    Context->VertexUploadUserVa = NULL;
    Context->VertexUploadMappedSize = 0;
    ZeroMemory(Context->VertexRingRegionFence, sizeof(Context->VertexRingRegionFence));
    Context->VertexRingClearedMask = (1u << PS4OGL_VTX_RING_REGIONS) - 1u;

    if ((Context->GpuInfo.Caps & PS4GPU_CAP_USER_BO_MAP) != 0 &&
        !Context->VertexUploadMapUnsupported)
    {
        PVOID UserVa = NULL;
        ULONGLONG MappedSize = 0;
        Status = Ps4KmtBoMap(Context->KmtDevice, Bo.Handle, &UserVa, &MappedSize);
        if (NT_SUCCESS(Status) && UserVa != NULL && MappedSize >= (ULONGLONG)AllocBytes)
        {
            Context->VertexUploadUserVa = UserVa;
            Context->VertexUploadMappedSize = MappedSize;
        }
        else
        {
            if (UserVa != NULL)
                Ps4KmtBoUnmap(Context->KmtDevice, Bo.Handle);
            if (Status == STATUS_NOT_SUPPORTED ||
                Status == STATUS_NOT_IMPLEMENTED ||
                Status == STATUS_INVALID_DEVICE_REQUEST ||
                Status == STATUS_INVALID_PARAMETER)
            {
                Context->VertexUploadMapUnsupported = TRUE;
            }
        }
    }

    return TRUE;
}

static BOOL
Ps4OglEnsureTargetBo(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    ULONG PitchPixels;
    ULONG SizeBytes;
    ULONG BoSizeBytes;
    PS4KMT_BO Bo;
    PS4KMT_BO ReadbackBo;
    ULONG SlotIdx;
    ULONG AllocatedSlots = 0;
    BOOL AnyVram = FALSE;
    LONG Status;

    if (!Context->HasHwGfx3d || Context->KmtDevice == NULL)
        return FALSE;

    if (Context->TargetRingCount > 0 &&
        Context->TargetBoHandle != 0 &&
        Context->TargetBoWidth == Context->Width &&
        Context->TargetBoHeight == Context->Height)
    {
        return TRUE;
    }

    Ps4OglDestroyTargetBo(Context);

    PitchPixels = (Context->Width + 63u) & ~63u;
    if (PitchPixels < 64u)
        PitchPixels = 64u;
    SizeBytes = PitchPixels * Context->Height * 4u;
    BoSizeBytes = (Context->GpuInfo.Caps & PS4GPU_CAP_GFX3D_MRT) != 0u
        ? PitchPixels * ((Context->Height + 7u) & ~7u) * 4u : SizeBytes;

    if (SizeBytes > Context->HwReadbackSizeBytes)
    {
        ULONG *NewBuf;
        if (Context->HwReadbackBuf == NULL)
            NewBuf = (ULONG *)HeapAlloc(GetProcessHeap(), 0, SizeBytes);
        else
            NewBuf = (ULONG *)HeapReAlloc(GetProcessHeap(), 0, Context->HwReadbackBuf, SizeBytes);
        if (NewBuf == NULL)
            return FALSE;
        Context->HwReadbackBuf = NewBuf;
        Context->HwReadbackSizeBytes = SizeBytes;
    }

    for (SlotIdx = 0; SlotIdx < PS4OGL_TARGET_RING_COUNT; SlotIdx++)
    {
        BOOL SlotIsVram = TRUE;

        ZeroMemory(&Bo, sizeof(Bo));
        Status = Ps4KmtBoCreate(Context->KmtDevice,
                                BoSizeBytes,
                                256u,
                                PS4GPU_BO_DOMAIN_VRAM,
                                PS4GPU_BO_FLAG_CPU_ACCESS,
                                &Bo);
        if (!NT_SUCCESS(Status) || Bo.Handle == 0)
        {
            if (SlotIdx == 0 || !Context->TargetRing[0].IsVram)
            {
                SlotIsVram = FALSE;
                ZeroMemory(&Bo, sizeof(Bo));
                Status = Ps4KmtBoCreate(Context->KmtDevice,
                                        BoSizeBytes,
                                        256u,
                                        PS4GPU_BO_DOMAIN_GTT,
                                        PS4GPU_BO_FLAG_CPU_ACCESS,
                                        &Bo);
            }
            if (!NT_SUCCESS(Status) || Bo.Handle == 0)
            {
                if (SlotIdx == 0)
                    return FALSE;
                break;
            }
        }

        Context->TargetRing[SlotIdx].BoHandle = Bo.Handle;
        Context->TargetRing[SlotIdx].IsVram = SlotIsVram;
        Context->TargetRing[SlotIdx].LastGfxFence = 0;
        Context->TargetRing[SlotIdx].LastSdmaFence = 0;
        Context->TargetRing[SlotIdx].LastFenceRing = 0;
        if (SlotIsVram)
            AnyVram = TRUE;
        AllocatedSlots++;
    }

    /* Allocate a persistent cached GTT staging BO alongside VRAM TargetBo so
     * framebuffer readback blits via sDMA COPY_LINEAR and avoids WC-VRAM CPU reads. */
    if (AnyVram)
    {
        ZeroMemory(&ReadbackBo, sizeof(ReadbackBo));
        Status = Ps4KmtBoCreate(Context->KmtDevice,
                                SizeBytes,
                                256u,
                                PS4GPU_BO_DOMAIN_GTT,
                                PS4GPU_BO_FLAG_CPU_ACCESS,
                                &ReadbackBo);
        if (NT_SUCCESS(Status) && ReadbackBo.Handle != 0)
        {
            Context->ReadbackGttBoHandle = ReadbackBo.Handle;
            Context->ReadbackGttBoSizeBytes = SizeBytes;
        }
    }

    Context->TargetRingCount = AllocatedSlots;
    Context->ActiveTargetSlot = 0;
    Context->TargetSlotNeedsWait = FALSE;
    Context->TargetBoHandle = Context->TargetRing[0].BoHandle;
    Context->TargetBoIsVram = Context->TargetRing[0].IsVram;
    Context->TargetBoWidth = Context->Width;
    Context->TargetBoHeight = Context->Height;
    Context->TargetBoPitchPixels = PitchPixels;
    Context->TargetBoSizeBytes = SizeBytes;
    return TRUE;
}

static BOOL
Ps4OglResizeBackBuffer(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    SIZE_T Bytes;
    ULONG *NewPixels;

    if (Context->BackBuffer != NULL &&
        Context->Width == Width &&
        Context->Height == Height)
    {
        return TRUE;
    }

    Bytes = (SIZE_T)Width * (SIZE_T)Height * sizeof(ULONG);
    NewPixels = (ULONG *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Bytes);
    if (NewPixels == NULL)
        return FALSE;

    if (Context->BackBuffer != NULL)
        HeapFree(GetProcessHeap(), 0, Context->BackBuffer);
    if (Context->FrontColorPixels != NULL)
    {
        HeapFree(GetProcessHeap(), 0, Context->FrontColorPixels);
        Context->FrontColorPixels = NULL;
    }
    Context->FrontColorHdc = NULL;

    Ps4OglDestroyTargetBo(Context);
    Context->BackBuffer = NewPixels;
    Context->Width = Width;
    Context->Height = Height;
    Context->Stride = Width * sizeof(ULONG);
    Context->HwVertCount = 0;
    Context->HwBatchUseMvp = FALSE;
    Context->MappedBatchActive = FALSE;
    Context->MappedBatchCount = 0;
    Context->MappedBatchUseMvp = FALSE;
    Context->PendingDraw.Active = FALSE;
    Context->PendingHwClear = FALSE;
    Context->HwRenderedToBo = FALSE;
    Context->SwDirty = FALSE;
    Context->CachedVisValid = FALSE;
    Context->CachedDrawableValid = FALSE;
    return TRUE;
}

static BOOL
Ps4OglRefreshDrawableForHdcEx(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_opt_ HDC TargetHdc,
    _In_ BOOL ForceRefresh)
{
    HDC EffectiveHdc = (TargetHdc != NULL) ? TargetHdc : Context->Hdc;
    DWORD NowTick;
    ULONG W, H;

    if (!ForceRefresh &&
        Context->CachedDrawableValid &&
        Context->BackBuffer != NULL &&
        Context->CachedDrawableHdc == EffectiveHdc)
    {
        BOOL ViewportMatches = TRUE;
        if (Context->FboState == NULL || Ps4OglFboGetDrawBinding(Context->FboState) == 0u)
        {
            if (Context->Native.Viewport.X != 0 ||
                Context->Native.Viewport.Y != 0 ||
                (ULONG)Context->Native.Viewport.Width != Context->Width ||
                (ULONG)Context->Native.Viewport.Height != Context->Height)
            {
                ViewportMatches = FALSE;
            }
        }
        if (ViewportMatches)
        {
            NowTick = GetTickCount();
            if ((DWORD)(NowTick - Context->CachedDrawableTickMs) < PS4OGL_DRAWABLE_CACHE_TTL_MS)
                return TRUE;
        }
    }

    Ps4OglGetDrawableSize(EffectiveHdc, &W, &H);
    if (W == Context->Width && H == Context->Height && Context->BackBuffer != NULL)
    {
        Context->CachedDrawableHdc = EffectiveHdc;
        Context->CachedDrawableTickMs = GetTickCount();
        Context->CachedDrawableValid = TRUE;
        return TRUE;
    }
    if (!Ps4OglResizeBackBuffer(Context, W, H))
        return FALSE;
    Ps4OglNativeEnsureDepthBuffer(&Context->Native, W, H);
    Context->CachedDrawableHdc = EffectiveHdc;
    Context->CachedDrawableTickMs = GetTickCount();
    Context->CachedDrawableValid = TRUE;
    return TRUE;
}

static BOOL
Ps4OglRefreshDrawableForHdc(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_opt_ HDC TargetHdc)
{
    return Ps4OglRefreshDrawableForHdcEx(Context, TargetHdc, TRUE);
}

static BOOL
Ps4OglRefreshDrawable(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    return Ps4OglRefreshDrawableForHdcEx(Context, Context->Hdc, FALSE);
}

static VOID
Ps4OglMaterializePendingClearCpu(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    ULONG Count;
    ULONG Color;
    ULONG I;

    if (!Context->PendingHwClear || Context->BackBuffer == NULL)
        return;

    Count = Context->Width * Context->Height;
    Color = Context->PendingClearArgb;
    for (I = 0; I < Count; I++)
        Context->BackBuffer[I] = Color;

    Context->PendingHwClear = FALSE;
    Context->SwDirty = TRUE;
}

static BOOL
Ps4OglUploadDrawableColorToSlot(PPS4OGL_CONTEXT Context, ULONG Slot, const ULONG *Pixels)
{
    ULONG Y;
    ULONG Pitch;
    NTSTATUS Status;

    if (Slot >= Context->TargetRingCount || Context->HwReadbackBuf == NULL)
        return FALSE;

    Ps4OglWaitTargetSlotReady(Context, Slot);
    if (Context->TargetRing[Slot].LastGfxFence != 0 || Context->TargetRing[Slot].LastSdmaFence != 0)
        return FALSE;

    Pitch = Context->TargetBoPitchPixels;
    for (Y = 0; Y < Context->Height; Y++)
    {
        /* Drawable CPU pixels are bottom-up; the GPU target is top-down. */
        ULONG *DstRow = Context->HwReadbackBuf + (SIZE_T)Y * Pitch;
        if (Pixels)
            CopyMemory(DstRow, Pixels + (SIZE_T)(Context->Height - 1u - Y) * Context->Width,
                       (SIZE_T)Context->Width * sizeof(ULONG));
        else
            ZeroMemory(DstRow, (SIZE_T)Context->Width * sizeof(ULONG));
    }

    Status = Ps4KmtBoWrite(Context->KmtDevice,
                           Context->TargetRing[Slot].BoHandle,
                           0,
                           Context->HwReadbackBuf,
                           Context->TargetBoSizeBytes);
    return NT_SUCCESS(Status);
}

static BOOL
Ps4OglUploadBackBufferToBo(PPS4OGL_CONTEXT Context)
{
    return Ps4OglEnsureTargetBo(Context) && Context->BackBuffer &&
        Ps4OglUploadDrawableColorToSlot(Context, Context->ActiveTargetSlot, Context->BackBuffer);
}

static __inline ULONG
Ps4OglGetColorWriteMask(
    _In_opt_ const PS4OGL_NATIVE_STATE *State)
{
    ULONG Mask = 0;
    if (State == NULL || State->Color.ColorMask == 0x0Fu)
        return 0xFFFFFFFFu;
    if (State->Color.ColorMask & 0x8u) Mask |= 0x00FF0000u; /* R */
    if (State->Color.ColorMask & 0x4u) Mask |= 0x0000FF00u; /* G */
    if (State->Color.ColorMask & 0x2u) Mask |= 0x000000FFu; /* B */
    if (State->Color.ColorMask & 0x1u) Mask |= 0xFF000000u; /* A */
    return Mask;
}

/* Convert GL RGBA mask (bit3=R..bit0=A) to GFX7 CB_TARGET_MASK (bit0=R..bit3=A). */
static __inline ULONG
Ps4OglGetHwColorMask(
    _In_opt_ const PS4OGL_NATIVE_STATE *State)
{
    ULONG Mask = 0;
    if (State == NULL || State->Color.ColorMask == 0x0Fu)
        return 0x0Fu;
    if (State->Color.ColorMask & 0x8u) Mask |= 0x1u; /* R */
    if (State->Color.ColorMask & 0x4u) Mask |= 0x2u; /* G */
    if (State->Color.ColorMask & 0x2u) Mask |= 0x4u; /* B */
    if (State->Color.ColorMask & 0x1u) Mask |= 0x8u; /* A */
    return Mask;
}

static BOOL
Ps4OglReadDrawableSlot(PPS4OGL_CONTEXT Context, ULONG Slot, ULONG *Pixels)
{
    ULONG Y;
    ULONG Pitch;
    ULONG BoHandle, ReadHandle;
    NTSTATUS Status;

    if (Context->KmtDevice == NULL || Slot >= Context->TargetRingCount ||
        Pixels == NULL || Context->HwReadbackBuf == NULL)
    {
        return FALSE;
    }

    Ps4OglWaitTargetSlotReady(Context, Slot);
    if (Context->TargetRing[Slot].LastGfxFence != 0 || Context->TargetRing[Slot].LastSdmaFence != 0)
    {
        return FALSE;
    }

    if (Context->LastHwFence != 0)
    {
        Status = Ps4OglTimedWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, Context->LastHwFence, 2000, NULL);
        if (!NT_SUCCESS(Status))
            return FALSE;
        Ps4OglOnGfxIdle(Context);
    }

    BoHandle = ReadHandle = Context->TargetRing[Slot].BoHandle;

    /* Copy VRAM render target -> cached GTT staging BO with a single sDMA blit so
     * CPU readback runs against cached system RAM instead of WC VRAM. */
    if (Context->TargetRing[Slot].IsVram &&
        Context->ReadbackGttBoHandle != 0 &&
        Context->ReadbackGttBoSizeBytes >= Context->TargetBoSizeBytes)
    {
        PS4GPU_ESCAPE_BLT_2D Blt;

        ZeroMemory(&Blt, sizeof(Blt));
        Blt.BltOp = PS4GPU_BLT_OP_COPY_LINEAR;
        Blt.DstBoHandle = Context->ReadbackGttBoHandle;
        Blt.SrcBoHandle = BoHandle;
        Blt.Width = Context->TargetBoSizeBytes;
        Blt.Height = 1u;
        Blt.BytesPerPixel = 4u;
        Blt.WaitIdle = 1u;

        Status = Ps4KmtBlt2d(Context->KmtDevice, &Blt);
        if (Status == STATUS_PENDING && Blt.Fence != 0)
        {
            Status = Ps4OglTimedWaitFence(Context->KmtDevice,
                                          PS4GPU_RING_SDMA0,
                                          Blt.Fence,
                                          2000,
                                          NULL);
        }
        if (NT_SUCCESS(Status))
            ReadHandle = Context->ReadbackGttBoHandle;
    }

    Status = Ps4KmtBoRead(Context->KmtDevice,
                          ReadHandle,
                          0,
                          Context->HwReadbackBuf,
                          Context->TargetBoSizeBytes);
    if (!NT_SUCCESS(Status) && ReadHandle != BoHandle)
    {
        Status = Ps4KmtBoRead(Context->KmtDevice,
                              BoHandle,
                              0,
                              Context->HwReadbackBuf,
                              Context->TargetBoSizeBytes);
    }
    if (!NT_SUCCESS(Status))
        return FALSE;

    Pitch = Context->TargetBoPitchPixels;
    for (Y = 0; Y < Context->Height; Y++)
    {
        const ULONG *SrcRow = Context->HwReadbackBuf + (SIZE_T)Y * Pitch;
        ULONG *DstRow = Pixels + (SIZE_T)(Context->Height - 1u - Y) * Context->Width;
        CopyMemory(DstRow, SrcRow, (SIZE_T)Context->Width * sizeof(ULONG));
    }

    return TRUE;
}

static BOOL
Ps4OglReadbackBoToBackBuffer(PPS4OGL_CONTEXT Context)
{
    if (!Context->HwRenderedToBo ||
        !Ps4OglReadDrawableSlot(Context, Context->ActiveTargetSlot, Context->BackBuffer))
        return FALSE;
    Context->HwRenderedToBo = FALSE;
    return TRUE;
}

static __inline float
Ps4OglClipPlaneDist(
    _In_ const PS4GPU_VERTEX *V,
    _In_ INT Plane)
{
    if (Plane == 0)
        return V->W - 1e-5f; /* W >= 1e-5 */
    if (Plane == 1)
        return V->Z + V->W;  /* Z >= -W (near plane) */
    return V->W - V->Z;      /* Z <= +W (far plane) */
}

static __inline VOID
Ps4OglLerpClipVertex(
    _In_ const PS4GPU_VERTEX *A,
    _In_ const PS4GPU_VERTEX *B,
    _In_ float T,
    _Out_ PPS4GPU_VERTEX Out)
{
    Out->X = A->X + (B->X - A->X) * T;
    Out->Y = A->Y + (B->Y - A->Y) * T;
    Out->Z = A->Z + (B->Z - A->Z) * T;
    Out->W = A->W + (B->W - A->W) * T;
    Out->R = A->R + (B->R - A->R) * T;
    Out->G = A->G + (B->G - A->G) * T;
    Out->B = A->B + (B->B - A->B) * T;
    Out->A = A->A + (B->A - A->A) * T;
    Out->U = A->U + (B->U - A->U) * T;
    Out->V = A->V + (B->V - A->V) * T;
    Out->Pad0 = 0.0f;
    Out->Pad1 = 0.0f;
}

static ULONG
Ps4OglClipPolygonPlane(
    _In_reads_(InCount) const PS4GPU_VERTEX *InPoly,
    _In_ ULONG InCount,
    _Out_writes_(9) PS4GPU_VERTEX *OutPoly,
    _In_ INT Plane)
{
    ULONG OutCount = 0;
    ULONG I;

    if (InCount < 3u)
        return 0;

    for (I = 0; I < InCount; I++)
    {
        const PS4GPU_VERTEX *Prev = &InPoly[(I == 0) ? (InCount - 1u) : (I - 1u)];
        const PS4GPU_VERTEX *Curr = &InPoly[I];
        float dPrev = Ps4OglClipPlaneDist(Prev, Plane);
        float dCurr = Ps4OglClipPlaneDist(Curr, Plane);
        BOOL PrevIn = (dPrev >= 0.0f);
        BOOL CurrIn = (dCurr >= 0.0f);

        if (CurrIn)
        {
            if (!PrevIn && OutCount < 9u)
            {
                float Denom = dPrev - dCurr;
                float T = (fabsf(Denom) > 1e-12f) ? (dPrev / Denom) : 0.0f;
                if (T < 0.0f) T = 0.0f;
                if (T > 1.0f) T = 1.0f;
                Ps4OglLerpClipVertex(Prev, Curr, T, &OutPoly[OutCount++]);
            }
            if (OutCount < 9u)
                OutPoly[OutCount++] = *Curr;
        }
        else if (PrevIn && OutCount < 9u)
        {
            float Denom = dPrev - dCurr;
            float T = (fabsf(Denom) > 1e-12f) ? (dPrev / Denom) : 0.0f;
            if (T < 0.0f) T = 0.0f;
            if (T > 1.0f) T = 1.0f;
            Ps4OglLerpClipVertex(Prev, Curr, T, &OutPoly[OutCount++]);
        }
    }

    return OutCount;
}

static __inline VOID
Ps4OglEvalBlendFactor(
    _In_ GLenum Factor,
    _In_ float Sr, _In_ float Sg, _In_ float Sb, _In_ float Sa,
    _In_ float Dr, _In_ float Dg, _In_ float Db, _In_ float Da,
    _In_reads_(4) const GLfloat BlendColor[4],
    _Out_ float *Fr, _Out_ float *Fg, _Out_ float *Fb, _Out_ float *Fa)
{
    switch (Factor)
    {
        case GL_ZERO:
            *Fr = *Fg = *Fb = *Fa = 0.0f;
            break;
        case GL_ONE:
            *Fr = *Fg = *Fb = *Fa = 1.0f;
            break;
        case GL_SRC_COLOR:
            *Fr = Sr; *Fg = Sg; *Fb = Sb; *Fa = Sa;
            break;
        case GL_ONE_MINUS_SRC_COLOR:
            *Fr = 1.0f - Sr; *Fg = 1.0f - Sg; *Fb = 1.0f - Sb; *Fa = 1.0f - Sa;
            break;
        case GL_DST_COLOR:
            *Fr = Dr; *Fg = Dg; *Fb = Db; *Fa = Da;
            break;
        case GL_ONE_MINUS_DST_COLOR:
            *Fr = 1.0f - Dr; *Fg = 1.0f - Dg; *Fb = 1.0f - Db; *Fa = 1.0f - Da;
            break;
        case GL_SRC_ALPHA:
            *Fr = *Fg = *Fb = *Fa = Sa;
            break;
        case GL_ONE_MINUS_SRC_ALPHA:
            *Fr = *Fg = *Fb = *Fa = 1.0f - Sa;
            break;
        case GL_DST_ALPHA:
            *Fr = *Fg = *Fb = *Fa = Da;
            break;
        case GL_ONE_MINUS_DST_ALPHA:
            *Fr = *Fg = *Fb = *Fa = 1.0f - Da;
            break;
        case GL_SRC_ALPHA_SATURATE:
        {
            float K = (Sa < (1.0f - Da)) ? Sa : (1.0f - Da);
            *Fr = *Fg = *Fb = K;
            *Fa = 1.0f;
            break;
        }
        case GL_CONSTANT_COLOR:
            *Fr = BlendColor[0]; *Fg = BlendColor[1]; *Fb = BlendColor[2]; *Fa = BlendColor[3];
            break;
        case GL_ONE_MINUS_CONSTANT_COLOR:
            *Fr = 1.0f - BlendColor[0]; *Fg = 1.0f - BlendColor[1];
            *Fb = 1.0f - BlendColor[2]; *Fa = 1.0f - BlendColor[3];
            break;
        case GL_CONSTANT_ALPHA:
            *Fr = *Fg = *Fb = *Fa = BlendColor[3];
            break;
        case GL_ONE_MINUS_CONSTANT_ALPHA:
            *Fr = *Fg = *Fb = *Fa = 1.0f - BlendColor[3];
            break;
        default:
            *Fr = *Fg = *Fb = *Fa = 1.0f;
            break;
    }
}

static __inline float
Ps4OglBlendChannel(
    _In_ GLenum Equation,
    _In_ float Source,
    _In_ float Destination,
    _In_ float SourceFactor,
    _In_ float DestinationFactor)
{
    switch (Equation)
    {
        case GL_MIN: return min(Source, Destination);
        case GL_MAX: return max(Source, Destination);
        case GL_FUNC_SUBTRACT:
            return Source * SourceFactor - Destination * DestinationFactor;
        case GL_FUNC_REVERSE_SUBTRACT:
            return Destination * DestinationFactor - Source * SourceFactor;
        default:
            return Source * SourceFactor + Destination * DestinationFactor;
    }
}

static __inline BOOL
Ps4OglDepthTestPass(
    _In_ GLenum Func,
    _In_ GLdepth FragZ,
    _In_ GLdepth BufZ)
{
    switch (Func)
    {
        case GL_NEVER:    return FALSE;
        case GL_LESS:     return FragZ < BufZ;
        case GL_EQUAL:    return FragZ == BufZ;
        case GL_LEQUAL:   return FragZ <= BufZ;
        case GL_GREATER:  return FragZ > BufZ;
        case GL_NOTEQUAL: return FragZ != BufZ;
        case GL_GEQUAL:   return FragZ >= BufZ;
        case GL_ALWAYS:   return TRUE;
        default:          return FragZ < BufZ;
    }
}

static VOID
Ps4OglSoftwareRasterizeClipTriangle(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ const PS4GPU_VERTEX *InV0,
    _In_ const PS4GPU_VERTEX *InV1,
    _In_ const PS4GPU_VERTEX *InV2,
    _In_ BOOL ForceAlphaBlend)
{
    PPS4OGL_NATIVE_STATE Native;
    PS4GPU_VERTEX PolyA[9];
    PS4GPU_VERTEX PolyB[9];
    ULONG PolyCount;
    ULONG TriIdx;
    ULONG WriteMask;
    BOOL UseDepth = FALSE;
    BOOL DepthWrite = FALSE;
    GLenum DepthFunc = GL_LESS;
    float DepthNear = 0.0f;
    float DepthFar = 1.0f;
    GLdepth *DepthBuf = NULL;
    BOOL UseBlend = ForceAlphaBlend;
    GLenum BlendSrc = GL_SRC_ALPHA;
    GLenum BlendDst = GL_ONE_MINUS_SRC_ALPHA;
    GLenum BlendSrcAlpha = GL_SRC_ALPHA;
    GLenum BlendDstAlpha = GL_ONE_MINUS_SRC_ALPHA;
    INT ClipMinX = 0;
    INT ClipMinY = 0;
    INT ClipMaxX;
    INT ClipMaxY;

    if (Context->BackBuffer == NULL || Context->Width == 0 || Context->Height == 0)
        return;
    Native = &Context->Native;

    ClipMaxX = (INT)Context->Width - 1;
    ClipMaxY = (INT)Context->Height - 1;

    WriteMask = Ps4OglGetColorWriteMask(Native);

    if (Native->Scissor.Enabled)
    {
        INT Sx0 = Native->Scissor.X;
        INT Sy0 = Native->Scissor.Y;
        LONGLONG Sx1 = (LONGLONG)Sx0 + Native->Scissor.Width - 1;
        LONGLONG Sy1 = (LONGLONG)Sy0 + Native->Scissor.Height - 1;
        if (Sx0 > ClipMinX) ClipMinX = Sx0;
        if (Sy0 > ClipMinY) ClipMinY = Sy0;
        if (ClipMinX > min(Sx1, ClipMaxX) || ClipMinY > min(Sy1, ClipMaxY))
            return;
        if (Sx1 < ClipMaxX) ClipMaxX = (INT)Sx1;
        if (Sy1 < ClipMaxY) ClipMaxY = (INT)Sy1;
    }

    if (Native->Depth.Test)
    {
        if (Ps4OglNativeEnsureDepthBuffer(Native, Context->Width, Context->Height))
        {
            UseDepth = TRUE;
            DepthWrite = Native->Depth.Mask ? TRUE : FALSE;
            DepthFunc = Native->Depth.Func;
            DepthNear = (float)Native->Viewport.Near;
            DepthFar = (float)Native->Viewport.Far;
            DepthBuf = Native->Depth.Buffer;
        }
    }

    if (Native->Color.BlendEnabled)
    {
        UseBlend = TRUE;
        BlendSrc = Native->Color.BlendSrc;
        BlendDst = Native->Color.BlendDst;
        BlendSrcAlpha = Native->Color.BlendSrcAlpha;
        BlendDstAlpha = Native->Color.BlendDstAlpha;
    }

    if (WriteMask == 0 && (!UseDepth || !DepthWrite))
        return;

    /* Clip in homogeneous clip space against W >= 1e-5, Z + W >= 0, W - Z >= 0. */
    PolyA[0] = *InV0;
    PolyA[1] = *InV1;
    PolyA[2] = *InV2;
    PolyCount = Ps4OglClipPolygonPlane(PolyA, 3u, PolyB, 0);
    if (PolyCount < 3u)
        return;
    PolyCount = Ps4OglClipPolygonPlane(PolyB, PolyCount, PolyA, 1);
    if (PolyCount < 3u)
        return;
    PolyCount = Ps4OglClipPolygonPlane(PolyA, PolyCount, PolyB, 2);
    if (PolyCount < 3u)
        return;

    for (TriIdx = 1u; TriIdx + 1u < PolyCount; TriIdx++)
    {
        const PS4GPU_VERTEX *V0 = &PolyB[0];
        const PS4GPU_VERTEX *V1 = &PolyB[TriIdx];
        const PS4GPU_VERTEX *V2 = &PolyB[TriIdx + 1u];
        float InvW0, InvW1, InvW2;
        float X0, Y0, Z0, X1, Y1, Z1, X2, Y2, Z2;
        float R0w, G0w, B0w, A0w;
        float R1w, G1w, B1w, A1w;
        float R2w, G2w, B2w, A2w;
        float Area, InvArea;
        INT MinX, MaxX, MinY, MaxY;
        INT X, Y;

        if (V0->W < 1e-6f || V1->W < 1e-6f || V2->W < 1e-6f)
            continue;

        InvW0 = 1.0f / V0->W;
        InvW1 = 1.0f / V1->W;
        InvW2 = 1.0f / V2->W;

        /* Map clip space [-1, 1] -> bottom-up BackBuffer pixel coords [0, W/H]. */
        X0 = ((V0->X * InvW0) * 0.5f + 0.5f) * (float)Context->Width;
        Y0 = ((V0->Y * InvW0) * 0.5f + 0.5f) * (float)Context->Height;
        Z0 = V0->Z * InvW0;
        X1 = ((V1->X * InvW1) * 0.5f + 0.5f) * (float)Context->Width;
        Y1 = ((V1->Y * InvW1) * 0.5f + 0.5f) * (float)Context->Height;
        Z1 = V1->Z * InvW1;
        X2 = ((V2->X * InvW2) * 0.5f + 0.5f) * (float)Context->Width;
        Y2 = ((V2->Y * InvW2) * 0.5f + 0.5f) * (float)Context->Height;
        Z2 = V2->Z * InvW2;

        Area = (X1 - X0) * (Y2 - Y0) - (Y1 - Y0) * (X2 - X0);
        if (fabsf(Area) < 1e-5f)
            continue;

        if (Native->Polygon.CullFlag)
        {
            BOOL IsFront = (Native->Polygon.FrontFace == GL_CW) ? (Area < 0.0f) : (Area > 0.0f);
            if (Native->Polygon.CullFaceMode == GL_FRONT_AND_BACK ||
                (Native->Polygon.CullFaceMode == GL_BACK && !IsFront) ||
                (Native->Polygon.CullFaceMode == GL_FRONT && IsFront))
            {
                continue;
            }
        }

        InvArea = 1.0f / Area;

        MinX = (INT)floorf(Ps4OglMinF(X0, Ps4OglMinF(X1, X2)));
        MaxX = (INT)ceilf(Ps4OglMaxF(X0, Ps4OglMaxF(X1, X2)));
        MinY = (INT)floorf(Ps4OglMinF(Y0, Ps4OglMinF(Y1, Y2)));
        MaxY = (INT)ceilf(Ps4OglMaxF(Y0, Ps4OglMaxF(Y1, Y2)));

        if (MinX < ClipMinX) MinX = ClipMinX;
        if (MinY < ClipMinY) MinY = ClipMinY;
        if (MaxX > ClipMaxX) MaxX = ClipMaxX;
        if (MaxY > ClipMaxY) MaxY = ClipMaxY;
        if (MinX > MaxX || MinY > MaxY)
            continue;

        R0w = V0->R * InvW0; G0w = V0->G * InvW0; B0w = V0->B * InvW0; A0w = V0->A * InvW0;
        R1w = V1->R * InvW1; G1w = V1->G * InvW1; B1w = V1->B * InvW1; A1w = V1->A * InvW1;
        R2w = V2->R * InvW2; G2w = V2->G * InvW2; B2w = V2->B * InvW2; A2w = V2->A * InvW2;

        for (Y = MinY; Y <= MaxY; Y++)
        {
            float Py = (float)Y + 0.5f;
            ULONG *Row = Context->BackBuffer + (SIZE_T)Y * Context->Width;
            GLdepth *DepthRow = UseDepth ? (DepthBuf + (SIZE_T)Y * Context->Width) : NULL;
            for (X = MinX; X <= MaxX; X++)
            {
                float Px = (float)X + 0.5f;
                float W0 = ((X1 - Px) * (Y2 - Py) - (Y1 - Py) * (X2 - Px)) * InvArea;
                float W1 = ((X2 - Px) * (Y0 - Py) - (Y2 - Py) * (X0 - Px)) * InvArea;
                float W2 = 1.0f - W0 - W1;
                if (W0 >= -1e-4f && W1 >= -1e-4f && W2 >= -1e-4f)
                {
                    float InvW = W0 * InvW0 + W1 * InvW1 + W2 * InvW2;
                    float WRecip;
                    float R, G, B, A;
                    ULONG OutPx;

                    if (InvW <= 1e-12f)
                        continue;

                    if (UseDepth)
                    {
                        float NdcZ = W0 * Z0 + W1 * Z1 + W2 * Z2;
                        float WinZ = (NdcZ * 0.5f + 0.5f) * (DepthFar - DepthNear) + DepthNear;
                        GLdepth FragZ;
                        if (WinZ < 0.0f) WinZ = 0.0f;
                        if (WinZ > 1.0f) WinZ = 1.0f;
                        FragZ = (GLdepth)(WinZ * (float)MAX_DEPTH + 0.5f);
                        if (!Ps4OglDepthTestPass(DepthFunc, FragZ, DepthRow[X]))
                            continue;
                        if (DepthWrite)
                            DepthRow[X] = FragZ;
                    }

                    if (WriteMask == 0)
                        continue;

                    /* Perspective-correct color interpolation: (C/W) / (1/W). */
                    WRecip = 1.0f / InvW;
                    R = (W0 * R0w + W1 * R1w + W2 * R2w) * WRecip;
                    G = (W0 * G0w + W1 * G1w + W2 * G2w) * WRecip;
                    B = (W0 * B0w + W1 * B1w + W2 * B2w) * WRecip;
                    A = (W0 * A0w + W1 * A1w + W2 * A2w) * WRecip;
                    if (R < 0.0f) R = 0.0f; else if (R > 1.0f) R = 1.0f;
                    if (G < 0.0f) G = 0.0f; else if (G > 1.0f) G = 1.0f;
                    if (B < 0.0f) B = 0.0f; else if (B > 1.0f) B = 1.0f;
                    if (A < 0.0f) A = 0.0f; else if (A > 1.0f) A = 1.0f;

                    if (UseBlend)
                    {
                        ULONG DstPx = Row[X];
                        float Dr = (float)((DstPx >> 16) & 0xFFu) / 255.0f;
                        float Dg = (float)((DstPx >> 8)  & 0xFFu) / 255.0f;
                        float Db = (float)(DstPx & 0xFFu) / 255.0f;
                        float Da = (float)((DstPx >> 24) & 0xFFu) / 255.0f;
                        float Sfr, Sfg, Sfb, Sfa;
                        float Dfr, Dfg, Dfb, Dfa;
                        float SrA[4], DrA[4];

                        Ps4OglEvalBlendFactor(BlendSrc, R, G, B, A, Dr, Dg, Db, Da,
                                              Native->Color.BlendColor,
                                              &Sfr, &Sfg, &Sfb, &Sfa);
                        Ps4OglEvalBlendFactor(BlendDst, R, G, B, A, Dr, Dg, Db, Da,
                                              Native->Color.BlendColor,
                                              &Dfr, &Dfg, &Dfb, &Dfa);
                        Ps4OglEvalBlendFactor(BlendSrcAlpha, R, G, B, A, Dr, Dg, Db, Da,
                                              Native->Color.BlendColor,
                                              &SrA[0], &SrA[1], &SrA[2], &Sfa);
                        Ps4OglEvalBlendFactor(BlendDstAlpha, R, G, B, A, Dr, Dg, Db, Da,
                                              Native->Color.BlendColor,
                                              &DrA[0], &DrA[1], &DrA[2], &Dfa);
                        R = Ps4OglBlendChannel(Native->Color.BlendEquationRgb,
                                               R, Dr, Sfr, Dfr);
                        G = Ps4OglBlendChannel(Native->Color.BlendEquationRgb,
                                               G, Dg, Sfg, Dfg);
                        B = Ps4OglBlendChannel(Native->Color.BlendEquationRgb,
                                               B, Db, Sfb, Dfb);
                        A = Ps4OglBlendChannel(Native->Color.BlendEquationAlpha,
                                               A, Da, Sfa, Dfa);
                    }

                    OutPx = Ps4OglPackArgb(Ps4OglFloatToByte(R),
                                           Ps4OglFloatToByte(G),
                                           Ps4OglFloatToByte(B),
                                           Ps4OglFloatToByte(A));
                    if (WriteMask == 0xFFFFFFFFu)
                        Row[X] = OutPx;
                    else
                        Row[X] = (Row[X] & ~WriteMask) | (OutPx & WriteMask);
                }
            }
        }

        Context->SwDirty = TRUE;
        Context->SwTriangles++;
    }
}

static BOOL
Ps4OglEnsureHwVertCapacity(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG Needed)
{
    ULONG NewCap;
    PS4GPU_VERTEX *NewBuf;

    if (Needed <= Context->HwVertCapacity)
        return TRUE;

    NewCap = Context->HwVertCapacity == 0 ? 192 : Context->HwVertCapacity;
    while (NewCap < Needed)
        NewCap *= 2;

    if (Context->HwVerts == NULL)
        NewBuf = (PS4GPU_VERTEX *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)NewCap * sizeof(PS4GPU_VERTEX));
    else
        NewBuf = (PS4GPU_VERTEX *)HeapReAlloc(GetProcessHeap(), 0, Context->HwVerts, (SIZE_T)NewCap * sizeof(PS4GPU_VERTEX));
    if (NewBuf == NULL)
        return FALSE;

    Context->HwVerts = NewBuf;
    Context->HwVertCapacity = NewCap;
    return TRUE;
}

static VOID
Ps4OglApplyViewportToClip(
    _In_ const PS4OGL_CONTEXT *Context,
    _Inout_ PPS4GPU_VERTEX V)
{
    const PS4OGL_NATIVE_STATE *Native = &Context->Native;
    GLint Vx, Vy;
    GLsizei Vw, Vh;
    float W, H, Sx, Sy, Tx, Ty;

    if (Context->Width == 0 || Context->Height == 0)
        return;

    Vx = Native->Viewport.X;
    Vy = Native->Viewport.Y;
    Vw = Native->Viewport.Width;
    Vh = Native->Viewport.Height;
    if (Vw <= 0 || Vh <= 0)
        return;

    if (Vx == 0 && Vy == 0 &&
        (ULONG)Vw == Context->Width &&
        (ULONG)Vh == Context->Height)
    {
        return;
    }

    W = (float)Context->Width;
    H = (float)Context->Height;
    Sx = (float)Vw / W;
    Sy = (float)Vh / H;
    Tx = (2.0f * (float)Vx + (float)Vw) / W - 1.0f;
    Ty = (2.0f * (float)Vy + (float)Vh) / H - 1.0f;

    V->X = V->X * Sx + V->W * Tx;
    V->Y = V->Y * Sy + V->W * Ty;
}

static __inline VOID
Ps4OglTransformVertexInPlace(
    _In_reads_(16) const float *M,
    _Inout_ PPS4GPU_VERTEX V)
{
    float X = M[0] * V->X + M[4] * V->Y + M[8]  * V->Z + M[12] * V->W;
    float Y = M[1] * V->X + M[5] * V->Y + M[9]  * V->Z + M[13] * V->W;
    float Z = M[2] * V->X + M[6] * V->Y + M[10] * V->Z + M[14] * V->W;
    float W = M[3] * V->X + M[7] * V->Y + M[11] * V->Z + M[15] * V->W;
    V->X = X;
    V->Y = Y;
    V->Z = Z;
    V->W = W;
}

static __inline BOOL
Ps4OglIsIdentityMat4(
    _In_reads_(16) const float *M)
{
    return (M[0]  == 1.0f && M[1]  == 0.0f && M[2]  == 0.0f && M[3]  == 0.0f &&
            M[4]  == 0.0f && M[5]  == 1.0f && M[6]  == 0.0f && M[7]  == 0.0f &&
            M[8]  == 0.0f && M[9]  == 0.0f && M[10] == 1.0f && M[11] == 0.0f &&
            M[12] == 0.0f && M[13] == 0.0f && M[14] == 0.0f && M[15] == 1.0f);
}

static __inline BOOL
Ps4OglCanUseGpuMvp(
    _In_ const PS4OGL_CONTEXT *Context)
{
    return Context->HasHwGfx3d &&
           !Context->Gfx3dDrawBoUnsupported &&
           !Context->Gfx3dDrawBoExUnsupported &&
           ((Context->GpuInfo.Caps & PS4GPU_CAP_GPU_MVP) != 0);
}

static VOID
Ps4OglFoldViewportIntoMvp(
    _In_ const PS4OGL_CONTEXT *Context,
    _In_reads_(16) const float *InMvp,
    _Out_writes_(16) float *OutMvp)
{
    const PS4OGL_NATIVE_STATE *Native = &Context->Native;
    GLint Vx, Vy;
    GLsizei Vw, Vh;
    float W, H, Sx, Sy, Tx, Ty;
    ULONG Col;

    if (Context->Width == 0 || Context->Height == 0)
    {
        CopyMemory(OutMvp, InMvp, 16u * sizeof(float));
        return;
    }

    Vx = Native->Viewport.X;
    Vy = Native->Viewport.Y;
    Vw = Native->Viewport.Width;
    Vh = Native->Viewport.Height;
    if (Vw <= 0 || Vh <= 0 ||
        (Vx == 0 && Vy == 0 &&
         (ULONG)Vw == Context->Width &&
         (ULONG)Vh == Context->Height))
    {
        CopyMemory(OutMvp, InMvp, 16u * sizeof(float));
        return;
    }

    W = (float)Context->Width;
    H = (float)Context->Height;
    Sx = (float)Vw / W;
    Sy = (float)Vh / H;
    Tx = (2.0f * (float)Vx + (float)Vw) / W - 1.0f;
    Ty = (2.0f * (float)Vy + (float)Vh) / H - 1.0f;

    /* Fold clip-space viewport mapping into column-major Mvp so GPU output
     * matches Ps4OglMulMat4Vec4 + Ps4OglApplyViewportToClip bit-for-bit. */
    for (Col = 0; Col < 4u; Col++)
    {
        ULONG B = Col * 4u;
        float Cx = InMvp[B + 0u];
        float Cy = InMvp[B + 1u];
        float Cz = InMvp[B + 2u];
        float Cw = InMvp[B + 3u];
        OutMvp[B + 0u] = Cx * Sx + Cw * Tx;
        OutMvp[B + 1u] = Cy * Sy + Cw * Ty;
        OutMvp[B + 2u] = Cz;
        OutMvp[B + 3u] = Cw;
    }
}

static VOID
Ps4OglFlushHwBatchSoftwareFallback(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    ULONG I;

    if (Context->HwRenderedToBo)
        Ps4OglReadbackBoToBackBuffer(Context);

    Ps4OglMaterializePendingClearCpu(Context);

    if (Context->MappedBatchActive &&
        Context->VertexUploadUserVa != NULL &&
        Context->MappedBatchCount >= 3u)
    {
        const PS4GPU_VERTEX *Src =
            (const PS4GPU_VERTEX *)((const UCHAR *)Context->VertexUploadUserVa +
                                    Context->MappedBatchOffset);
        BOOL ForceAlphaBlend = (Context->MappedBatchFlags & PS4GPU_DRAW_FLAG_ALPHA_BLEND) != 0;
        ULONG Count = Context->MappedBatchCount;

        for (I = 0; I + 2u < Count; I += 3u)
        {
            if (Context->MappedBatchUseMvp)
            {
                PS4GPU_VERTEX V0 = Src[I + 0u];
                PS4GPU_VERTEX V1 = Src[I + 1u];
                PS4GPU_VERTEX V2 = Src[I + 2u];
                Ps4OglTransformVertexInPlace(Context->MappedBatchMvp, &V0);
                Ps4OglTransformVertexInPlace(Context->MappedBatchMvp, &V1);
                Ps4OglTransformVertexInPlace(Context->MappedBatchMvp, &V2);
                Ps4OglSoftwareRasterizeClipTriangle(Context, &V0, &V1, &V2, ForceAlphaBlend);
            }
            else
            {
                Ps4OglSoftwareRasterizeClipTriangle(Context,
                                                    &Src[I + 0u],
                                                    &Src[I + 1u],
                                                    &Src[I + 2u],
                                                    ForceAlphaBlend);
            }
        }
        Context->MappedBatchActive = FALSE;
        Context->MappedBatchCount = 0;
        Context->MappedBatchUseMvp = FALSE;
    }

    if (Context->HwVertCount >= 3u)
    {
        BOOL ForceAlphaBlend = (Context->HwBatchFlags & PS4GPU_DRAW_FLAG_ALPHA_BLEND) != 0;
        for (I = 0; I + 2u < Context->HwVertCount; I += 3u)
        {
            if (Context->HwBatchUseMvp)
            {
                PS4GPU_VERTEX V0 = Context->HwVerts[I + 0u];
                PS4GPU_VERTEX V1 = Context->HwVerts[I + 1u];
                PS4GPU_VERTEX V2 = Context->HwVerts[I + 2u];
                Ps4OglTransformVertexInPlace(Context->HwBatchMvp, &V0);
                Ps4OglTransformVertexInPlace(Context->HwBatchMvp, &V1);
                Ps4OglTransformVertexInPlace(Context->HwBatchMvp, &V2);
                Ps4OglSoftwareRasterizeClipTriangle(Context, &V0, &V1, &V2, ForceAlphaBlend);
            }
            else
            {
                Ps4OglSoftwareRasterizeClipTriangle(Context,
                                                    &Context->HwVerts[I + 0u],
                                                    &Context->HwVerts[I + 1u],
                                                    &Context->HwVerts[I + 2u],
                                                    ForceAlphaBlend);
            }
        }
    }
    Context->HwVertCount = 0;
    Context->HwBatchUseMvp = FALSE;
}

static BOOL
Ps4OglFlushHwBatch(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ BOOL WaitIdle)
{
    ULONG Offset = 0;
    BOOL NeedClear;
    ULONG BaseFlags;
    BOOL DrawBoFailedUnsupported = FALSE;
    BOOL MappedDrawFailed = FALSE;

    if (!Context->PendingHwClear &&
        Context->HwVertCount == 0 &&
        !Context->MappedBatchActive)
    {
        if (WaitIdle)
        {
            if (Context->TargetSlotNeedsWait)
                Ps4OglWaitTargetSlotReady(Context, Context->ActiveTargetSlot);
            if (Context->LastHwFence != 0 && Context->KmtDevice != NULL)
            {
                Ps4OglTimedWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, Context->LastHwFence, 2000, NULL);
                Ps4OglOnGfxIdle(Context);
            }
            if (Context->ActiveTargetSlot < Context->TargetRingCount &&
                (Context->TargetRing[Context->ActiveTargetSlot].LastGfxFence != 0 ||
                 Context->TargetRing[Context->ActiveTargetSlot].LastSdmaFence != 0))
            {
                Ps4OglWaitTargetSlotReady(Context, Context->ActiveTargetSlot);
            }
        }
        return TRUE;
    }

    if (!Ps4OglSatisfyQueuedSync(Context))
        return FALSE;

    if (!Context->HasHwGfx3d || !Ps4OglEnsureTargetBo(Context))
    {
        Ps4OglFlushHwBatchSoftwareFallback(Context);
        if (Ps4OglIsFrontDrawBuffer(Context) && !Ps4OglFboDrawsFrontColor(Context->FboState))
            Context->DefaultFbFrontDirty = TRUE;
        return TRUE;
    }

    if (Ps4OglIsFrontDrawBuffer(Context) && !Ps4OglFboDrawsFrontColor(Context->FboState))
        Context->DefaultFbFrontDirty = TRUE;

    if (Context->TargetSlotNeedsWait)
        Ps4OglWaitTargetSlotReady(Context, Context->ActiveTargetSlot);

    NeedClear = Context->PendingHwClear;

    /* If CPU software drew onto BackBuffer and no full clear supersedes it, upload first. */
    if (Context->SwDirty && !NeedClear)
    {
        if (!Ps4OglUploadBackBufferToBo(Context))
        {
            Ps4OglFlushHwBatchSoftwareFallback(Context);
            return TRUE;
        }
        Context->HwRenderedToBo = TRUE;
        Context->SwDirty = FALSE;
    }

    if (Context->HwVertCount == 0 && !Context->MappedBatchActive)
    {
        if (NeedClear)
        {
            PS4GPU_ESCAPE_GFX3D_CLEAR ClearReq;
            LONG Status;

            ZeroMemory(&ClearReq, sizeof(ClearReq));
            ClearReq.TargetBoHandle = Context->TargetBoHandle;
            ClearReq.Width = Context->TargetBoWidth;
            ClearReq.Height = Context->TargetBoHeight;
            ClearReq.PitchPixels = Context->TargetBoPitchPixels;
            ClearReq.ArgbColor = Context->PendingClearArgb;
            ClearReq.WaitIdle = WaitIdle ? 1u : 0u;

            Status = Ps4KmtGfx3dClear(Context->KmtDevice, &ClearReq);
            if (!NT_SUCCESS(Status))
            {
                Ps4OglFlushHwBatchSoftwareFallback(Context);
                return TRUE;
            }
            Context->PendingHwClear = FALSE;
            Context->HwRenderedToBo = TRUE;
            Context->SwDirty = FALSE;
            if (WaitIdle)
            {
                Ps4OglOnGfxIdle(Context);
            }
            else if (ClearReq.Fence != 0)
            {
                Context->LastHwFence = ClearReq.Fence;
                if (Context->ActiveTargetSlot < Context->TargetRingCount)
                {
                    Context->TargetRing[Context->ActiveTargetSlot].LastGfxFence = ClearReq.Fence;
                    Context->TargetRing[Context->ActiveTargetSlot].LastFenceRing = PS4GPU_RING_GFX;
                }
            }
            Context->HwDrawCalls++;
        }
        return TRUE;
    }

    /* Zero-copy fast path: submit vertices already emitted into user-mapped GTT ring. */
    if (Context->MappedBatchActive &&
        Context->MappedBatchCount >= 3u &&
        Context->VertexUploadBoHandle != 0 &&
        Context->VertexUploadUserVa != NULL)
    {
        ULONG VertCount = Context->MappedBatchCount - (Context->MappedBatchCount % 3u);
        ULONG ByteOffset = Context->MappedBatchOffset;
        ULONG ByteLen = VertCount * (ULONG)sizeof(PS4GPU_VERTEX);
        ULONG Flags = Context->MappedBatchFlags;
        ULONGLONG Fence = 0;
        LONG Status = STATUS_UNSUCCESSFUL;
        BOOL Submitted = FALSE;

        if (NeedClear)
            Flags |= PS4GPU_DRAW_FLAG_CLEAR_FIRST;
        if (WaitIdle && Context->HwVertCount == 0)
            Flags |= PS4GPU_DRAW_FLAG_WAIT_IDLE;

        MemoryBarrier();

        if (Context->MappedBatchUseMvp && !Context->Gfx3dDrawBoExUnsupported)
        {
            PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX Req;

            ZeroMemory(&Req, sizeof(Req));
            Req.TargetBoHandle = Context->TargetBoHandle;
            Req.TargetWidth = Context->TargetBoWidth;
            Req.TargetHeight = Context->TargetBoHeight;
            Req.TargetPitchPixels = Context->TargetBoPitchPixels;
            Req.VertexBoHandle = Context->VertexUploadBoHandle;
            Req.VertexCount = VertCount;
            Req.VertexBoOffset = (ULONGLONG)ByteOffset;
            Req.ClearColorArgb = Context->PendingClearArgb;
            Req.Flags = Flags | PS4GPU_DRAW_FLAG_USE_MVP;
            CopyMemory(Req.Mvp, Context->MappedBatchMvp, sizeof(Req.Mvp));

            Status = Ps4KmtGfx3dDrawBoEx(Context->KmtDevice, &Req);
            if (NT_SUCCESS(Status))
            {
                Fence = Req.Fence;
                Submitted = TRUE;
            }
            else
            {
                PPS4GPU_VERTEX MappedVerts =
                    (PPS4GPU_VERTEX)((PUCHAR)Context->VertexUploadUserVa + ByteOffset);
                ULONG Vi;

                if (Status == STATUS_INVALID_PARAMETER ||
                    Status == STATUS_NOT_SUPPORTED ||
                    Status == STATUS_NOT_IMPLEMENTED ||
                    Status == STATUS_INVALID_DEVICE_REQUEST)
                {
                    Context->Gfx3dDrawBoExUnsupported = TRUE;
                }

                for (Vi = 0; Vi < VertCount; Vi++)
                    Ps4OglTransformVertexInPlace(Context->MappedBatchMvp, &MappedVerts[Vi]);
                MemoryBarrier();
                Context->MappedBatchUseMvp = FALSE;
                Flags &= ~PS4GPU_DRAW_FLAG_USE_MVP;
            }
        }

        if (!Submitted && !Context->Gfx3dDrawBoUnsupported)
        {
            if (Context->MappedBatchUseMvp)
            {
                PPS4GPU_VERTEX MappedVerts =
                    (PPS4GPU_VERTEX)((PUCHAR)Context->VertexUploadUserVa + ByteOffset);
                ULONG Vi;
                for (Vi = 0; Vi < VertCount; Vi++)
                    Ps4OglTransformVertexInPlace(Context->MappedBatchMvp, &MappedVerts[Vi]);
                MemoryBarrier();
                Context->MappedBatchUseMvp = FALSE;
            }

            Flags &= ~PS4GPU_DRAW_FLAG_USE_MVP;
            Status = Ps4KmtGfx3dDrawBo(Context->KmtDevice,
                                       Context->TargetBoHandle,
                                       Context->TargetBoWidth,
                                       Context->TargetBoHeight,
                                       Context->TargetBoPitchPixels,
                                       0,
                                       0,
                                       0,
                                       0,
                                       Context->VertexUploadBoHandle,
                                       (ULONGLONG)ByteOffset,
                                       VertCount,
                                       Context->PendingClearArgb,
                                       Flags,
                                       &Fence,
                                       NULL);
            if (NT_SUCCESS(Status))
            {
                Submitted = TRUE;
            }
            else if (Status == STATUS_INVALID_PARAMETER ||
                     Status == STATUS_NOT_SUPPORTED ||
                     Status == STATUS_NOT_IMPLEMENTED ||
                     Status == STATUS_INVALID_DEVICE_REQUEST)
            {
                DrawBoFailedUnsupported = TRUE;
            }
        }

        if (Submitted)
        {
            BOOL DidWaitIdle = (WaitIdle && Context->HwVertCount == 0);

            Context->MappedBatchActive = FALSE;
            Context->MappedBatchCount = 0;
            Context->MappedBatchUseMvp = FALSE;
            NeedClear = FALSE;
            Context->PendingHwClear = FALSE;
            Context->HwRenderedToBo = TRUE;
            Context->SwDirty = FALSE;
            if (DidWaitIdle)
            {
                Ps4OglOnGfxIdle(Context);
            }
            else if (Fence != 0)
            {
                Context->LastHwFence = Fence;
                if (Context->ActiveTargetSlot < Context->TargetRingCount)
                {
                    Context->TargetRing[Context->ActiveTargetSlot].LastGfxFence = Fence;
                    Context->TargetRing[Context->ActiveTargetSlot].LastFenceRing = PS4GPU_RING_GFX;
                }
                Ps4OglMarkVertexRingRangeFence(Context, ByteOffset, ByteLen, Fence);
            }
            Context->HwDrawCalls++;
            Context->HwTriangles += (VertCount / 3u);
            if (Context->HwVertCount == 0)
                return TRUE;
        }
        else
        {
            /* Copy mapped vertices to CPU HwVerts and fall through to inline 63-vertex path. */
            if (Context->HwVertCount == 0 && Ps4OglEnsureHwVertCapacity(Context, VertCount))
            {
                CopyMemory(Context->HwVerts,
                           (const UCHAR *)Context->VertexUploadUserVa + ByteOffset,
                           ByteLen);
                if (Context->MappedBatchUseMvp)
                {
                    ULONG Vi;
                    for (Vi = 0; Vi < VertCount; Vi++)
                        Ps4OglTransformVertexInPlace(Context->MappedBatchMvp, &Context->HwVerts[Vi]);
                }
                Context->HwVertCount = VertCount;
                Context->HwBatchFlags = Context->MappedBatchFlags & ~PS4GPU_DRAW_FLAG_USE_MVP;
                Context->HwBatchUseMvp = FALSE;
                Context->MappedBatchActive = FALSE;
                Context->MappedBatchCount = 0;
                Context->MappedBatchUseMvp = FALSE;
                MappedDrawFailed = TRUE;
            }
            else
            {
                Ps4OglFlushHwBatchSoftwareFallback(Context);
                return TRUE;
            }
        }
    }

    BaseFlags = Context->HwBatchFlags;

    /* Fast path for CPU-staged vertices: copy into persistent GTT VertexUploadBo
     * (via user VA when mapped, else Ps4KmtBoWrite) and submit via DRAW_BO / DRAW_BO_EX. */
    if (!Context->Gfx3dDrawBoUnsupported && !DrawBoFailedUnsupported && !MappedDrawFailed)
    {
        ULONG MaxBoVerts = PS4GPU_GFX3D_MAX_BO_VERTICES - (PS4GPU_GFX3D_MAX_BO_VERTICES % 3u);

        while (Offset + 2u < Context->HwVertCount)
        {
            ULONG Remaining = Context->HwVertCount - Offset;
            ULONG ChunkVerts = (Remaining > MaxBoVerts) ? MaxBoVerts : Remaining;
            ULONG ChunkBytes;
            ULONG UploadOffset;
            ULONG Flags = BaseFlags;
            ULONGLONG Fence = 0;
            LONG Status = STATUS_UNSUCCESSFUL;
            BOOL IsLast;
            BOOL Submitted = FALSE;

            ChunkVerts -= (ChunkVerts % 3u);
            if (ChunkVerts < 3u)
                break;

            ChunkBytes = ChunkVerts * (ULONG)sizeof(PS4GPU_VERTEX);
            if (!Ps4OglEnsureVertexUploadBo(Context, ChunkBytes))
                break;

            if (!Ps4OglAllocVertexRingSpace(Context, ChunkBytes, 256u, &UploadOffset))
                break;

            if (Context->VertexUploadUserVa != NULL)
            {
                CopyMemory((PUCHAR)Context->VertexUploadUserVa + UploadOffset,
                           &Context->HwVerts[Offset],
                           ChunkBytes);
                MemoryBarrier();
            }
            else
            {
                Status = Ps4KmtBoWrite(Context->KmtDevice,
                                       Context->VertexUploadBoHandle,
                                       (ULONGLONG)UploadOffset,
                                       &Context->HwVerts[Offset],
                                       ChunkBytes);
                if (!NT_SUCCESS(Status))
                    break;
            }

            IsLast = (Offset + ChunkVerts >= Context->HwVertCount);
            if (NeedClear)
                Flags |= PS4GPU_DRAW_FLAG_CLEAR_FIRST;
            if (WaitIdle && IsLast)
                Flags |= PS4GPU_DRAW_FLAG_WAIT_IDLE;

            if (Context->HwBatchUseMvp && !Context->Gfx3dDrawBoExUnsupported)
            {
                PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX Req;

                ZeroMemory(&Req, sizeof(Req));
                Req.TargetBoHandle = Context->TargetBoHandle;
                Req.TargetWidth = Context->TargetBoWidth;
                Req.TargetHeight = Context->TargetBoHeight;
                Req.TargetPitchPixels = Context->TargetBoPitchPixels;
                Req.VertexBoHandle = Context->VertexUploadBoHandle;
                Req.VertexCount = ChunkVerts;
                Req.VertexBoOffset = (ULONGLONG)UploadOffset;
                Req.ClearColorArgb = Context->PendingClearArgb;
                Req.Flags = Flags | PS4GPU_DRAW_FLAG_USE_MVP;
                CopyMemory(Req.Mvp, Context->HwBatchMvp, sizeof(Req.Mvp));

                Status = Ps4KmtGfx3dDrawBoEx(Context->KmtDevice, &Req);
                if (NT_SUCCESS(Status))
                {
                    Fence = Req.Fence;
                    Submitted = TRUE;
                }
                else
                {
                    ULONG Vi;

                    if (Status == STATUS_INVALID_PARAMETER ||
                        Status == STATUS_NOT_SUPPORTED ||
                        Status == STATUS_NOT_IMPLEMENTED ||
                        Status == STATUS_INVALID_DEVICE_REQUEST)
                    {
                        Context->Gfx3dDrawBoExUnsupported = TRUE;
                    }

                    for (Vi = Offset; Vi < Context->HwVertCount; Vi++)
                        Ps4OglTransformVertexInPlace(Context->HwBatchMvp, &Context->HwVerts[Vi]);
                    Context->HwBatchUseMvp = FALSE;
                    BaseFlags &= ~PS4GPU_DRAW_FLAG_USE_MVP;
                    Flags &= ~PS4GPU_DRAW_FLAG_USE_MVP;

                    if (Context->VertexUploadUserVa != NULL)
                    {
                        CopyMemory((PUCHAR)Context->VertexUploadUserVa + UploadOffset,
                                   &Context->HwVerts[Offset],
                                   ChunkBytes);
                        MemoryBarrier();
                    }
                    else
                    {
                        Status = Ps4KmtBoWrite(Context->KmtDevice,
                                               Context->VertexUploadBoHandle,
                                               (ULONGLONG)UploadOffset,
                                               &Context->HwVerts[Offset],
                                               ChunkBytes);
                        if (!NT_SUCCESS(Status))
                            break;
                    }
                }
            }

            if (!Submitted)
            {
                if (Context->HwBatchUseMvp)
                {
                    ULONG Vi;
                    for (Vi = Offset; Vi < Context->HwVertCount; Vi++)
                        Ps4OglTransformVertexInPlace(Context->HwBatchMvp, &Context->HwVerts[Vi]);
                    Context->HwBatchUseMvp = FALSE;
                    BaseFlags &= ~PS4GPU_DRAW_FLAG_USE_MVP;
                    if (Context->VertexUploadUserVa != NULL)
                    {
                        CopyMemory((PUCHAR)Context->VertexUploadUserVa + UploadOffset,
                                   &Context->HwVerts[Offset],
                                   ChunkBytes);
                        MemoryBarrier();
                    }
                    else
                    {
                        Status = Ps4KmtBoWrite(Context->KmtDevice,
                                               Context->VertexUploadBoHandle,
                                               (ULONGLONG)UploadOffset,
                                               &Context->HwVerts[Offset],
                                               ChunkBytes);
                        if (!NT_SUCCESS(Status))
                            break;
                    }
                }

                Flags &= ~PS4GPU_DRAW_FLAG_USE_MVP;
                Status = Ps4KmtGfx3dDrawBo(Context->KmtDevice,
                                           Context->TargetBoHandle,
                                           Context->TargetBoWidth,
                                           Context->TargetBoHeight,
                                           Context->TargetBoPitchPixels,
                                           0,
                                           0,
                                           0,
                                           0,
                                           Context->VertexUploadBoHandle,
                                           (ULONGLONG)UploadOffset,
                                           ChunkVerts,
                                           Context->PendingClearArgb,
                                           Flags,
                                           &Fence,
                                           NULL);
                if (!NT_SUCCESS(Status))
                {
                    if (Status == STATUS_INVALID_PARAMETER ||
                        Status == STATUS_NOT_SUPPORTED ||
                        Status == STATUS_NOT_IMPLEMENTED ||
                        Status == STATUS_INVALID_DEVICE_REQUEST)
                    {
                        DrawBoFailedUnsupported = TRUE;
                    }
                    break;
                }
            }

            NeedClear = FALSE;
            Context->PendingHwClear = FALSE;
            Context->HwRenderedToBo = TRUE;
            Context->SwDirty = FALSE;
            Context->VertexUploadBoWriteOffset = UploadOffset + ChunkBytes;
            if (WaitIdle && IsLast)
            {
                Ps4OglOnGfxIdle(Context);
            }
            else if (Fence != 0)
            {
                Context->LastHwFence = Fence;
                if (Context->ActiveTargetSlot < Context->TargetRingCount)
                {
                    Context->TargetRing[Context->ActiveTargetSlot].LastGfxFence = Fence;
                    Context->TargetRing[Context->ActiveTargetSlot].LastFenceRing = PS4GPU_RING_GFX;
                }
                Ps4OglMarkVertexRingRangeFence(Context, UploadOffset, ChunkBytes, Fence);
            }
            Context->HwDrawCalls++;
            Context->HwTriangles += (ChunkVerts / 3u);
            Offset += ChunkVerts;
        }
    }

    /* Fallback path: inline 63-vertex Ps4KmtGfx3dDraw when VertexUploadBo or
     * GFX3D_DRAW_BO is unavailable. */
    if (Offset + 2u < Context->HwVertCount && Context->HwBatchUseMvp)
    {
        ULONG Vi;
        for (Vi = Offset; Vi < Context->HwVertCount; Vi++)
            Ps4OglTransformVertexInPlace(Context->HwBatchMvp, &Context->HwVerts[Vi]);
        Context->HwBatchUseMvp = FALSE;
        BaseFlags &= ~PS4GPU_DRAW_FLAG_USE_MVP;
    }

    while (Offset + 2u < Context->HwVertCount)
    {
        ULONG Remaining = Context->HwVertCount - Offset;
        ULONG ChunkVerts = Remaining;
        PS4GPU_ESCAPE_GFX3D_DRAW DrawReq;
        ULONG Flags = BaseFlags & ~PS4GPU_DRAW_FLAG_USE_MVP;
        LONG Status;
        BOOL IsLast;

        if (ChunkVerts > PS4OGL_HW_CHUNK_MAX_VERTS)
            ChunkVerts = PS4OGL_HW_CHUNK_MAX_VERTS;
        ChunkVerts -= (ChunkVerts % 3u);
        if (ChunkVerts < 3u)
            break;

        IsLast = (Offset + ChunkVerts >= Context->HwVertCount);
        if (NeedClear)
            Flags |= PS4GPU_DRAW_FLAG_CLEAR_FIRST;
        if (WaitIdle && IsLast)
            Flags |= PS4GPU_DRAW_FLAG_WAIT_IDLE;

        ZeroMemory(&DrawReq, sizeof(DrawReq));
        DrawReq.TargetBoHandle = Context->TargetBoHandle;
        DrawReq.Width = Context->TargetBoWidth;
        DrawReq.Height = Context->TargetBoHeight;
        DrawReq.PitchPixels = Context->TargetBoPitchPixels;
        DrawReq.ClearColorArgb = Context->PendingClearArgb;
        DrawReq.Flags = Flags;
        DrawReq.VertexCount = ChunkVerts;
        CopyMemory(DrawReq.Vertices,
                   &Context->HwVerts[Offset],
                   (SIZE_T)ChunkVerts * sizeof(PS4GPU_VERTEX));

        Status = Ps4KmtGfx3dDraw(Context->KmtDevice, &DrawReq);
        if (!NT_SUCCESS(Status))
        {
            /* Seamlessly finish remaining batch on CPU without dropping a frame. */
            if (Offset > 0)
            {
                ULONG Left = Context->HwVertCount - Offset;
                MoveMemory(Context->HwVerts, &Context->HwVerts[Offset], (SIZE_T)Left * sizeof(PS4GPU_VERTEX));
                Context->HwVertCount = Left;
                Context->PendingHwClear = FALSE;
            }
            Ps4OglFlushHwBatchSoftwareFallback(Context);
            return TRUE;
        }

        if (DrawBoFailedUnsupported)
        {
            Context->Gfx3dDrawBoUnsupported = TRUE;
            DrawBoFailedUnsupported = FALSE;
        }

        NeedClear = FALSE;
        Context->PendingHwClear = FALSE;
        Context->HwRenderedToBo = TRUE;
        Context->SwDirty = FALSE;
        if (WaitIdle && IsLast)
        {
            Ps4OglOnGfxIdle(Context);
        }
        else if (DrawReq.Fence != 0)
        {
            Context->LastHwFence = DrawReq.Fence;
            if (Context->ActiveTargetSlot < Context->TargetRingCount)
            {
                Context->TargetRing[Context->ActiveTargetSlot].LastGfxFence = DrawReq.Fence;
                Context->TargetRing[Context->ActiveTargetSlot].LastFenceRing = PS4GPU_RING_GFX;
            }
        }
        Context->HwDrawCalls++;
        Context->HwTriangles += (ChunkVerts / 3u);
        Offset += ChunkVerts;
    }

    Context->HwVertCount = 0;
    Context->HwBatchUseMvp = FALSE;
    return TRUE;
}

static VOID
Ps4OglSyncHwToBackBuffer(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    if (Context == NULL)
        return;

    if (Context->HwVertCount > 0 ||
        Context->MappedBatchActive ||
        (Context->PendingHwClear && Context->HasHwGfx3d))
    {
        Ps4OglFlushHwBatch(Context, TRUE);
    }

    if (Context->HwRenderedToBo)
        Ps4OglReadbackBoToBackBuffer(Context);

    if (Context->PendingHwClear)
        Ps4OglMaterializePendingClearCpu(Context);
}

typedef HRESULT (WINAPI *PFN_DWM_IS_COMPOSITION_ENABLED)(BOOL *pfEnabled);

static BOOL
Ps4OglIsDwmCompositionEnabled(VOID)
{
    static volatile LONG DwmInitState = 0;
    static PFN_DWM_IS_COMPOSITION_ENABLED PfnDwmIsCompositionEnabled = NULL;
    static volatile LONG CachedEnabled = 0;
    static volatile LONG CachedTickMs = 0;
    DWORD Now;
    LONG PrevTick;

    if (InterlockedCompareExchange(&DwmInitState, 0, 0) == 0)
    {
        if (InterlockedCompareExchange(&DwmInitState, 1, 0) == 0)
        {
            HMODULE DwmMod = GetModuleHandleW(L"dwmapi.dll");
            if (DwmMod == NULL)
                DwmMod = LoadLibraryW(L"dwmapi.dll");
            if (DwmMod != NULL)
            {
                PfnDwmIsCompositionEnabled =
                    (PFN_DWM_IS_COMPOSITION_ENABLED)GetProcAddress(
                        DwmMod, "DwmIsCompositionEnabled");
            }
            InterlockedExchange(&DwmInitState, 2);
        }
        else
        {
            while (InterlockedCompareExchange(&DwmInitState, 0, 0) == 1)
                Sleep(0);
        }
    }

    if (PfnDwmIsCompositionEnabled == NULL)
        return FALSE;

    Now = GetTickCount();
    PrevTick = InterlockedCompareExchange(&CachedTickMs, 0, 0);
    if (PrevTick != 0 && (DWORD)(Now - (DWORD)PrevTick) < 250u)
        return InterlockedCompareExchange(&CachedEnabled, 0, 0) != 0;

    {
        BOOL Enabled = FALSE;
        if (SUCCEEDED(PfnDwmIsCompositionEnabled(&Enabled)))
        {
            InterlockedExchange(&CachedEnabled, Enabled ? 1 : 0);
            InterlockedExchange(&CachedTickMs, (LONG)(Now ? Now : 1u));
            return Enabled;
        }
    }

    return FALSE;
}

static BOOL
Ps4OglTryDirectHwPresent(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ HDC TargetHdc,
    _In_ BOOL Front,
    _In_ BOOL UseAsyncSubmit,
    _In_ BOOL RotateRing)
{
    HWND Hwnd;
    HWND Foreground;
    HWND RootHwnd;
    HWND Above;
    HWND Child;
    POINT Origin;
    RECT ClientScreen;
    RECT Overlap;
    INT ScreenW;
    INT ScreenH;
    DWORD NowTick;
    BOOL VisCacheHit;
    PS4GPU_ESCAPE_PRESENT_BO Present;
    ULONG ActiveSlot;
    LONG Status;

    if (Context == NULL || TargetHdc == NULL ||
        Context->KmtDevice == NULL ||
        !Context->HasHwGfx3d ||
        (Front ? (!Context->FrontColorOnGpu || Context->FrontColorSlot >= Context->TargetRingCount)
               : (!Context->HwRenderedToBo || Context->SwDirty || Context->TargetBoHandle == 0 ||
                  Context->ActiveTargetSlot >= Context->TargetRingCount)) ||
        Context->TargetBoWidth != Context->Width ||
        Context->TargetBoHeight != Context->Height ||
        Context->Width == 0 || Context->Height == 0)
    {
        return FALSE;
    }

    /* When DWM desktop composition is active, direct scanout blits bypass the
     * DWM redirection surface and get overwritten or corrupt compositor output. */
    if (Ps4OglIsDwmCompositionEnabled())
    {
        Context->CachedVisValid = FALSE;
        return FALSE;
    }

    if ((Context->GpuInfo.Caps & PS4GPU_CAP_HW_2D_BLT) == 0)
        return FALSE;

    Hwnd = WindowFromDC(TargetHdc);
    if (Hwnd == NULL || !IsWindow(Hwnd) || !IsWindowVisible(Hwnd) || IsIconic(Hwnd))
    {
        Context->CachedVisValid = FALSE;
        return FALSE;
    }

    Origin.x = 0;
    Origin.y = 0;
    if (!ClientToScreen(Hwnd, &Origin))
    {
        Context->CachedVisValid = FALSE;
        return FALSE;
    }

    ScreenW = GetSystemMetrics(SM_CXSCREEN);
    ScreenH = GetSystemMetrics(SM_CYSCREEN);
    if (Origin.x < 0 || Origin.y < 0 || Origin.x >= ScreenW || Origin.y >= ScreenH)
    {
        Context->CachedVisValid = FALSE;
        return FALSE;
    }

    ClientScreen.left = Origin.x;
    ClientScreen.top = Origin.y;
    ClientScreen.right = Origin.x + (LONG)Context->Width;
    ClientScreen.bottom = Origin.y + (LONG)Context->Height;
    if (ClientScreen.right > ScreenW || ClientScreen.bottom > ScreenH)
    {
        Context->CachedVisValid = FALSE;
        return FALSE;
    }

    Foreground = GetForegroundWindow();
    NowTick = GetTickCount();
    VisCacheHit =
        Context->CachedVisValid &&
        Context->CachedVisUnoccluded &&
        Context->CachedVisHwnd == Hwnd &&
        Context->CachedVisForeground == Foreground &&
        EqualRect(&Context->CachedVisClientScreen, &ClientScreen) &&
        ((DWORD)(NowTick - Context->CachedVisTickMs) < PS4OGL_VIS_CACHE_TTL_MS);

    if (!VisCacheHit)
    {
        BOOL Unoccluded = TRUE;
        HRGN VisRgn;
        UINT WalkCount;

        /* Ensure the DC visible region is a single unclipped rectangle covering the client area. */
        VisRgn = CreateRectRgn(0, 0, 0, 0);
        if (VisRgn != NULL)
        {
            INT Got = GetRandomRgn(TargetHdc, VisRgn, SYSRGN);
            if (Got == 1)
            {
                RECT RgnBox;
                INT RgnType = GetRgnBox(VisRgn, &RgnBox);
                DeleteObject(VisRgn);
                if (RgnType != SIMPLEREGION ||
                    RgnBox.left > ClientScreen.left ||
                    RgnBox.top > ClientScreen.top ||
                    RgnBox.right < ClientScreen.right ||
                    RgnBox.bottom < ClientScreen.bottom)
                {
                    Unoccluded = FALSE;
                }
            }
            else
            {
                DeleteObject(VisRgn);
            }
        }

        /* Fall back to GDI if any visible child window overlaps the GL client area. */
        if (Unoccluded)
        {
            WalkCount = 0;
            for (Child = GetWindow(Hwnd, GW_CHILD);
                 Child != NULL && WalkCount < 256u;
                 Child = GetWindow(Child, GW_HWNDNEXT), WalkCount++)
            {
                RECT ChildRect;
                if (!IsWindowVisible(Child))
                    continue;
                if (GetWindowRect(Child, &ChildRect) &&
                    ChildRect.right > ChildRect.left &&
                    ChildRect.bottom > ChildRect.top &&
                    IntersectRect(&Overlap, &ChildRect, &ClientScreen))
                {
                    Unoccluded = FALSE;
                    break;
                }
            }
        }

        /* Fall back to GDI if any visible top-level window above us overlaps the client area. */
        if (Unoccluded)
        {
            RootHwnd = GetAncestor(Hwnd, GA_ROOT);
            if (RootHwnd == NULL)
                RootHwnd = Hwnd;

            WalkCount = 0;
            for (Above = GetWindow(RootHwnd, GW_HWNDPREV);
                 Above != NULL && WalkCount < 256u;
                 Above = GetWindow(Above, GW_HWNDPREV), WalkCount++)
            {
                RECT AboveRect;
                LONG ExStyle;

                if (!IsWindowVisible(Above) || IsIconic(Above))
                    continue;

                ExStyle = GetWindowLongW(Above, GWL_EXSTYLE);
                if ((ExStyle & WS_EX_LAYERED) != 0)
                {
                    BYTE Alpha = 255;
                    DWORD LayerFlags = 0;
                    if (GetLayeredWindowAttributes(Above, NULL, &Alpha, &LayerFlags) &&
                        (LayerFlags & LWA_ALPHA) != 0 && Alpha == 0)
                    {
                        continue;
                    }
                }

                if (GetWindowRect(Above, &AboveRect) &&
                    AboveRect.right > AboveRect.left &&
                    AboveRect.bottom > AboveRect.top &&
                    IntersectRect(&Overlap, &AboveRect, &ClientScreen))
                {
                    Unoccluded = FALSE;
                    break;
                }
            }
        }

        Context->CachedVisHwnd = Hwnd;
        Context->CachedVisForeground = Foreground;
        Context->CachedVisClientScreen = ClientScreen;
        Context->CachedVisTickMs = NowTick;
        Context->CachedVisUnoccluded = Unoccluded;
        Context->CachedVisValid = TRUE;

        if (!Unoccluded)
            return FALSE;
    }

    ActiveSlot = Front ? Context->FrontColorSlot : Context->ActiveTargetSlot;

    /* In synchronous mode, guarantee GFX7 rendering has completed before sDMA0 reads TargetBo.
     * In async mode, kernel Ps4_2dPresentBo orders sDMA0 after GFX7 on GPU via POLL_REG_MEM. */
    if (!UseAsyncSubmit)
    {
        Ps4OglWaitTargetSlotReady(Context, ActiveSlot);
        if (Front && (Context->TargetRing[ActiveSlot].LastGfxFence != 0 ||
                      Context->TargetRing[ActiveSlot].LastSdmaFence != 0))
            return FALSE;
        if (Context->LastHwFence != 0)
        {
            Ps4OglTimedWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, Context->LastHwFence, 2000, NULL);
            Ps4OglOnGfxIdle(Context);
        }
    }
    else if (!RotateRing)
    {
        /* Non-rotating GL_FRONT async present: bound in-flight depth to 2 frames so sDMA0
         * stays pipelined without CPU stalls or unbounded ring backlog. */
        ULONGLONG OldFrontFence = Context->FrontPresentFence[Context->FrontPresentNext];
        if (OldFrontFence != 0ULL)
        {
            Ps4OglTimedWaitFence(Context->KmtDevice, PS4GPU_RING_SDMA0, OldFrontFence, 2000, NULL);
            Context->FrontPresentFence[Context->FrontPresentNext] = 0ULL;
        }
    }

    ZeroMemory(&Present, sizeof(Present));
    Present.SrcBoHandle = Context->TargetRing[ActiveSlot].BoHandle;
    Present.SrcPitchBytes = Context->TargetBoPitchPixels * 4u;
    Present.SrcX = 0;
    Present.SrcY = 0;
    Present.DstX = (ULONG)ClientScreen.left;
    Present.DstY = (ULONG)ClientScreen.top;
    Present.Width = Context->Width;
    Present.Height = Context->Height;
    Present.Flags = Ps4OglGetDrawableSwapInterval(Hwnd) > 0 ? PS4GPU_PRESENT_FLAG_WAIT_VBLANK : 0u;
    if (UseAsyncSubmit)
        Present.Flags |= PS4GPU_PRESENT_FLAG_ASYNC;

    Status = Ps4KmtPresentBo(Context->KmtDevice, &Present);
    if (!NT_SUCCESS(Status) && UseAsyncSubmit &&
        (Status == STATUS_INVALID_PARAMETER ||
         Status == STATUS_NOT_SUPPORTED ||
         Status == STATUS_NOT_IMPLEMENTED ||
         Status == STATUS_INVALID_DEVICE_REQUEST))
    {
        Context->AsyncPresentUnsupported = TRUE;
        UseAsyncSubmit = FALSE;
        RotateRing = FALSE;
        if (Context->LastHwFence != 0)
        {
            Ps4OglTimedWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, Context->LastHwFence, 2000, NULL);
            Ps4OglOnGfxIdle(Context);
        }
        Present.Flags &= ~PS4GPU_PRESENT_FLAG_ASYNC;
        Status = Ps4KmtPresentBo(Context->KmtDevice, &Present);
    }
    if (!NT_SUCCESS(Status))
        return FALSE;

    if (UseAsyncSubmit && RotateRing && Context->TargetRingCount > 1u)
    {
        if (ActiveSlot < Context->TargetRingCount && Present.Fence != 0)
        {
            Context->TargetRing[ActiveSlot].LastSdmaFence = Present.Fence;
            Context->TargetRing[ActiveSlot].LastFenceRing = PS4GPU_RING_SDMA0;
        }

        Context->ActiveTargetSlot = (ActiveSlot + 1u) % Context->TargetRingCount;
        Context->TargetBoHandle = Context->TargetRing[Context->ActiveTargetSlot].BoHandle;
        Context->TargetBoIsVram = Context->TargetRing[Context->ActiveTargetSlot].IsVram;
        Context->HwRenderedToBo = FALSE;
        Context->TargetSlotNeedsWait = TRUE;
    }
    else if (UseAsyncSubmit && !RotateRing)
    {
        if (Present.Fence != 0ULL)
        {
            Context->FrontPresentFence[Context->FrontPresentNext] = Present.Fence;
            Context->FrontPresentNext = (Context->FrontPresentNext + 1u) & 1u;
            if (ActiveSlot < Context->TargetRingCount)
            {
                Context->TargetRing[ActiveSlot].LastSdmaFence = Present.Fence;
                Context->TargetRing[ActiveSlot].LastFenceRing = PS4GPU_RING_SDMA0;
            }
        }
        if (!Front)
            Context->TargetSlotNeedsWait = FALSE;
    }
    else if (ActiveSlot < Context->TargetRingCount)
    {
        Context->TargetRing[ActiveSlot].LastSdmaFence = 0;
        Context->TargetRing[ActiveSlot].LastGfxFence = 0;
        Context->TargetRing[ActiveSlot].LastFenceRing = 0;
    }

    return TRUE;
}

static BOOL
Ps4OglIsFrontDrawBuffer(
    _In_ const PS4OGL_CONTEXT *Context)
{
    GLenum Mode;

    if (Context == NULL)
        return FALSE;
    if (!Context->DoubleBuffered)
        return TRUE;
    if (Ps4OglFboDrawsFrontAndBack(Context->FboState))
        return FALSE;
    if (Context->FboState != NULL && Ps4OglFboGetDrawBinding(Context->FboState) == 0u)
    {
        GLint Val = 0;
        if (Ps4OglFboHandleGetIntegerv(Context->FboState, GL_DRAW_BUFFER, &Val))
        {
            Mode = (GLenum)Val;
            return (Mode == GL_FRONT || Mode == GL_FRONT_AND_BACK ||
                    Mode == GL_FRONT_LEFT || Mode == GL_FRONT_RIGHT);
        }
    }
    Mode = Context->BufferMode;
    return (Mode == GL_FRONT || Mode == GL_FRONT_AND_BACK ||
            Mode == GL_FRONT_LEFT || Mode == GL_FRONT_RIGHT);
}

static BOOL
Ps4OglTryDwmGpuPresent(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ HDC TargetHdc,
    _In_ BOOL Front,
    _In_ BOOL AllowAsyncRingRotate,
    _In_ BOOL ForceSyncPresent)
{
    PS4OGL_WGL_PRESENTBUFFERS_CB Cb;
    PS4OGL_PRESENT_CALL_CTX CallCtx;
    HWND Hwnd;
    POINT ClientOrigin;
    RECT WindowRect;
    LUID AdapterLuid;
    ULONG ClientOffsetX = 0;
    ULONG ClientOffsetY = 0;
    ULONG Attempt;

    if (Context == NULL || TargetHdc == NULL ||
        Ps4OglPresentBuffersCb == NULL ||
        Context->KmtDevice == NULL ||
        !Context->HasHwGfx3d ||
        (Front ? (!Context->FrontColorOnGpu || Context->FrontColorSlot >= Context->TargetRingCount)
               : (!Context->HwRenderedToBo || Context->SwDirty || Context->TargetBoHandle == 0)) ||
        Context->Width == 0 || Context->Height == 0)
    {
        return FALSE;
    }

    Hwnd = WindowFromDC(TargetHdc);
    if (Hwnd == NULL || !IsWindow(Hwnd))
        return FALSE;

    ZeroMemory(&AdapterLuid, sizeof(AdapterLuid));
    Ps4KmtGetAdapterLuid(Context->KmtDevice, &AdapterLuid);
    if (AdapterLuid.LowPart == 0 && AdapterLuid.HighPart == 0 &&
        Ps4OglGetAdapterLuidCb != NULL)
    {
        (VOID)Ps4OglGetAdapterLuidCb(TargetHdc, &AdapterLuid);
    }
    if (AdapterLuid.LowPart == 0 && AdapterLuid.HighPart == 0)
        return FALSE;

    ClientOrigin.x = 0;
    ClientOrigin.y = 0;
    ZeroMemory(&WindowRect, sizeof(WindowRect));
    if (ClientToScreen(Hwnd, &ClientOrigin) && GetWindowRect(Hwnd, &WindowRect))
    {
        if (ClientOrigin.x >= WindowRect.left)
            ClientOffsetX = (ULONG)(ClientOrigin.x - WindowRect.left);
        if (ClientOrigin.y >= WindowRect.top)
            ClientOffsetY = (ULONG)(ClientOrigin.y - WindowRect.top);
    }

    for (Attempt = 0; Attempt < 5u; ++Attempt)
    {
        BOOL Ok;

        ZeroMemory(&CallCtx, sizeof(CallCtx));
        CallCtx.Signature = PS4OGL_PRESENT_CALL_SIGNATURE;
        CallCtx.Context = Context;
        CallCtx.Front = Front;
        CallCtx.AllowAsyncRingRotate = AllowAsyncRingRotate;
        CallCtx.ForceSyncPresent = ForceSyncPresent;
        CallCtx.ClientOffsetX = ClientOffsetX;
        CallCtx.ClientOffsetY = ClientOffsetY;

        ZeroMemory(&Cb, sizeof(Cb));
        Cb.Version = 2u;
        Cb.SyncType = Ps4OglGetDrawableSwapInterval(Hwnd);
        Cb.AdapterLuid = AdapterLuid;
        Cb.PrivateData = &CallCtx;
        Cb.UpdateRect.left = (LONG)ClientOffsetX;
        Cb.UpdateRect.top = (LONG)ClientOffsetY;
        Cb.UpdateRect.right = (LONG)(ClientOffsetX + Context->Width);
        Cb.UpdateRect.bottom = (LONG)(ClientOffsetY + Context->Height);

        Ok = Ps4OglPresentBuffersCb(TargetHdc, &Cb);
        if (!Ok)
        {
            Context->DwmGpuSurfacePresented = FALSE;
            Context->DwmDropFence = 0ULL;
            return FALSE;
        }

        if (CallCtx.GpuCopyOk || CallCtx.DirectHwOk)
        {
            /* Copy completion alone does not publish the DWM surface. */
            Context->DwmGpuSurfacePresented = CallCtx.GpuCopyOk;
            if (CallCtx.GpuCopyOk)
            {
                Context->DwmGpuSurfaceHwnd = Hwnd;
                Context->DwmGpuSurfaceW = Context->Width;
                Context->DwmGpuSurfaceH = Context->Height;
            }
            Context->DwmDropFence = 0ULL;
            return TRUE;
        }

        if (!CallCtx.CallbackInvoked)
        {
            /* DWM already publishing GPU surface for this window/size -> S_FALSE
             * pacing drop (application running faster than compositor refresh).
             * Pace to 1-2 frames in flight via hardware MSI wait so GFX7 stays
             * continuously busy without CPU spinning at 100% queuing excess frames. */
            if (!Front && Context->DwmGpuSurfacePresented &&
                Context->DwmGpuSurfaceHwnd == Hwnd &&
                Context->DwmGpuSurfaceW == Context->Width &&
                Context->DwmGpuSurfaceH == Context->Height)
            {
                ULONGLONG CurFence = Context->LastHwFence;
                if (Context->DwmDropFence != 0ULL && Context->KmtDevice != NULL)
                {
                    if (!NT_SUCCESS(Ps4KmtWaitFence(Context->KmtDevice,
                                              PS4GPU_RING_GFX,
                                              Context->DwmDropFence,
                                              500u,
                                              NULL)))
                    {
                        return FALSE;
                    }
                }
                Context->DwmDropFence = CurFence;
                return TRUE;
            }

            /* First frame E_PENDING while DwmDxGpuWorker creates the shared GPU
             * texture (~1-2 ms). Yield briefly and retry before falling back. */
            if (Attempt + 1u < 5u)
            {
                Sleep(2);
                continue;
            }
        }

        break;
    }

    return FALSE;
}

BOOL WINAPI
DrvPresentBuffers(
    _In_ HDC Hdc,
    _In_ PPS4OGL_WGL_PRESENTBUFFERS PresentData)
{
    PPS4OGL_PRESENT_CALL_CTX CallCtx = NULL;
    PPS4OGL_CONTEXT Context = NULL;
    ULONG ClientOffsetX = 0;
    ULONG ClientOffsetY = 0;
    BOOL Front;
    ULONG SlotIndex;

    if (PresentData == NULL || Hdc == NULL)
        return FALSE;

    if (PresentData->PrivateData != NULL)
    {
        PPS4OGL_PRESENT_CALL_CTX Candidate =
            (PPS4OGL_PRESENT_CALL_CTX)PresentData->PrivateData;
        if (Candidate->Signature == PS4OGL_PRESENT_CALL_SIGNATURE)
        {
            CallCtx = Candidate;
            CallCtx->CallbackInvoked = TRUE;
            Context = CallCtx->Context;
            ClientOffsetX = CallCtx->ClientOffsetX;
            ClientOffsetY = CallCtx->ClientOffsetY;
        }
    }

    if (Context == NULL)
        Context = Ps4OglCurrentContext();
    if (Context == NULL)
        return FALSE;
    Front = CallCtx != NULL && CallCtx->Front;
    SlotIndex = Front ? Context->FrontColorSlot : Context->ActiveTargetSlot;
    if (SlotIndex >= Context->TargetRingCount)
        return FALSE;

    if (PresentData->hSurface == NULL)
    {
        BOOL UseAsync = FALSE;
        BOOL RotateRing = FALSE;
        BOOL DirectOk;

        if (CallCtx != NULL && !CallCtx->ForceSyncPresent)
        {
            BOOL CapsAsync =
                ((Context->GpuInfo.Caps & PS4GPU_CAP_ASYNC_PRESENT) != 0) &&
                !Context->AsyncPresentUnsupported;
            if (CapsAsync)
            {
                UseAsync = CallCtx->AllowAsyncRingRotate
                    ? (Context->TargetRingCount > 1u)
                    : TRUE;
                RotateRing = CallCtx->AllowAsyncRingRotate && (Context->TargetRingCount > 1u);
            }
        }

        DirectOk = Ps4OglTryDirectHwPresent(Context, Hdc, Front, UseAsync, RotateRing);
        if (CallCtx != NULL)
            CallCtx->DirectHwOk = DirectOk;
        return DirectOk;
    }

    if (Context->KmtDevice == NULL ||
        !Context->HasHwGfx3d ||
        (Front ? !Context->FrontColorOnGpu : Context->SwDirty) ||
        Context->TargetRing[SlotIndex].BoHandle == 0 ||
        Context->TargetBoPitchPixels == 0 ||
        Context->Width == 0 || Context->Height == 0)
    {
        return FALSE;
    }

    {
        LONG Status = Ps4KmtPresentBoToSharedSurface(Context->KmtDevice,
                                                     Context->TargetRing[SlotIndex].BoHandle,
                                                     Context->TargetBoPitchPixels * 4u,
                                                     Context->Width,
                                                     Context->Height,
                                                     PresentData->hSurface,
                                                     ClientOffsetX,
                                                     ClientOffsetY);
        if (!NT_SUCCESS(Status))
            return FALSE;
    }

    /* Ps4KmtPresentBoToSharedSurface waited for both GFX7
     * (via sDMA0 POLL_REG_MEM) and the sDMA0 copy into DWM's shared surface. */
    {
        PPS4OGL_TARGET_SLOT Slot = &Context->TargetRing[SlotIndex];

        Slot->LastGfxFence = 0;
        Slot->LastSdmaFence = 0;
        Slot->LastFenceRing = 0;
    }
    if (!Front)
        Context->TargetSlotNeedsWait = FALSE;
    if (CallCtx != NULL)
        CallCtx->GpuCopyOk = TRUE;
    return TRUE;
}

static BOOL
Ps4OglSaveFrontColor(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ HDC Hdc)
{
    ULONG BackSlot = Context->ActiveTargetSlot;

    if (Context->HwRenderedToBo && Context->TargetRingCount > 1u)
    {
        ULONG FrontSlot = (BackSlot + 1u) % Context->TargetRingCount;
        PS4GPU_ESCAPE_BLT_2D Blt;
        NTSTATUS Status;

        /* PFD_SWAP_COPY keeps the back image intact. Retain the front in an idle ring BO. */
        ZeroMemory(&Blt, sizeof(Blt));
        Blt.BltOp = PS4GPU_BLT_OP_COPY_LINEAR;
        Blt.DstBoHandle = Context->TargetRing[FrontSlot].BoHandle;
        Blt.SrcBoHandle = Context->TargetBoHandle;
        Blt.Width = Context->TargetBoSizeBytes;
        Blt.Height = 1u;
        Blt.BytesPerPixel = sizeof(ULONG);
        Status = Ps4KmtBlt2d(Context->KmtDevice, &Blt);
        if (Status == STATUS_SUCCESS || (Status == STATUS_PENDING && Blt.Fence != 0))
        {
            if (Blt.Fence != 0)
            {
                Context->TargetRing[FrontSlot].LastSdmaFence = Blt.Fence;
                Context->TargetRing[FrontSlot].LastFenceRing = PS4GPU_RING_SDMA0;
                Context->TargetRing[BackSlot].LastSdmaFence = Blt.Fence;
                Context->TargetRing[BackSlot].LastFenceRing = PS4GPU_RING_SDMA0;
                if (Blt.Fence > Context->LastGlSdmaFence)
                    Context->LastGlSdmaFence = Blt.Fence;
            }
            Context->FrontColorSlot = FrontSlot;
            Context->FrontColorOnGpu = TRUE;
            goto saved;
        }
    }

    Ps4OglSyncHwToBackBuffer(Context);
    if (Context->HwRenderedToBo || Context->PendingHwClear ||
        Context->HwVertCount != 0u || Context->MappedBatchActive || Context->BackBuffer == NULL)
    {
        SetLastError(ERROR_READ_FAULT);
        return FALSE;
    }
    {
        SIZE_T Bytes = (SIZE_T)Context->Stride * Context->Height;
        if (Context->FrontColorPixels == NULL)
        {
            Context->FrontColorPixels = HeapAlloc(GetProcessHeap(), 0, Bytes);
            if (Context->FrontColorPixels == NULL)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return FALSE;
            }
        }
        CopyMemory(Context->FrontColorPixels, Context->BackBuffer, Bytes);
        Context->FrontColorOnGpu = FALSE;
    }

saved:
    Context->FrontColorDirty = FALSE;
    if (Context->FrontColorHdc != Hdc)
    {
        Context->FrontColorHdc = Hdc;
        Context->FrontColorWindow = Hdc == Context->Hdc ? Context->Hwnd : WindowFromDC(Hdc);
    }
    return TRUE;
}

static BOOL
Ps4OglPresentPixels(PPS4OGL_CONTEXT Context, HDC Hdc, const ULONG *Pixels)
{
    BITMAPINFO BitmapInfo;
    INT Copied;

    ZeroMemory(&BitmapInfo, sizeof(BitmapInfo));
    BitmapInfo.bmiHeader.biSize = sizeof(BitmapInfo.bmiHeader);
    BitmapInfo.bmiHeader.biWidth = (LONG)Context->Width;
    BitmapInfo.bmiHeader.biHeight = (LONG)Context->Height;
    BitmapInfo.bmiHeader.biPlanes = 1;
    BitmapInfo.bmiHeader.biBitCount = 32;
    BitmapInfo.bmiHeader.biCompression = BI_RGB;
    BitmapInfo.bmiHeader.biSizeImage = Context->Stride * Context->Height;
    Copied = SetDIBitsToDevice(Hdc, 0, 0, Context->Width, Context->Height,
                              0, 0, 0, Context->Height, Pixels, &BitmapInfo, DIB_RGB_COLORS);
    GdiFlush();
    return Copied != 0;
}

static BOOL
Ps4OglFrontColorMatchesDrawable(const PS4OGL_CONTEXT *Context)
{
    return Context->FrontColorHdc != NULL &&
        (Context->FrontColorHdc == Context->Hdc ||
         (Context->FrontColorWindow != NULL && Context->FrontColorWindow == Context->Hwnd));
}

static BOOL
Ps4OglPresentFrontColor(PPS4OGL_CONTEXT Context)
{
    HDC Hdc = Context->Hdc;

    if (!Ps4OglRefreshDrawableForHdc(Context, Hdc))
        return FALSE;
    if (!Context->FrontColorDirty || !Ps4OglFrontColorMatchesDrawable(Context))
        return TRUE;

    if (Context->FrontColorOnGpu &&
        (Ps4OglIsDwmCompositionEnabled()
            ? Ps4OglTryDwmGpuPresent(Context, Hdc, TRUE, FALSE, TRUE)
            : Ps4OglTryDirectHwPresent(Context, Hdc, TRUE, FALSE, FALSE)))
        return TRUE;

    if (!Context->FrontColorPixels)
    {
        Context->FrontColorPixels = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)Context->Stride * Context->Height);
        if (!Context->FrontColorPixels)
            return FALSE;
    }
    return Ps4OglReadDrawableSlot(Context, Context->FrontColorSlot, Context->FrontColorPixels) &&
        Ps4OglPresentPixels(Context, Hdc, Context->FrontColorPixels);
}

static BOOL
Ps4OglPresentEx(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ HDC TargetHdc,
    _In_ BOOL AllowAsyncRingRotate,
    _In_ BOOL ForceSyncPresent)
{
    BOOL SaveFrontColor;

    if (Context == NULL || TargetHdc == NULL)
        return FALSE;
    if (!Ps4OglSatisfyQueuedSync(Context))
        return FALSE;

    if (!Ps4OglRefreshDrawableForHdc(Context, TargetHdc))
        return FALSE;

    SaveFrontColor = AllowAsyncRingRotate && Context->CoreProfile && Context->DoubleBuffered;
    if (SaveFrontColor)
        AllowAsyncRingRotate = FALSE;
    Context->DefaultFbFrontDirty = FALSE;

    /* Fast path: GFX7 rendered directly into top-down VRAM TargetBo — blit straight
     * to DWM's shared GPU texture (when composed) or DCE8 scanout (when uncomposed)
     * via hardware sDMA0 with zero CPU readback. */
    if (Context->HasHwGfx3d &&
        !Context->SwDirty &&
        (Context->HwVertCount > 0 ||
         Context->MappedBatchActive ||
         Context->PendingHwClear ||
         Context->HwRenderedToBo))
    {
        if (Ps4OglIsDwmCompositionEnabled() && Ps4OglPresentBuffersCb != NULL)
        {
            if (Ps4OglEnsureTargetBo(Context))
            {
                /* Flush GFX7 asynchronously; sDMA0 orders after GFX7 on GPU via POLL_REG_MEM. */
                Ps4OglFlushHwBatch(Context, FALSE);
                if (Context->HwRenderedToBo && !Context->SwDirty &&
                    Ps4OglTryDwmGpuPresent(Context, TargetHdc, FALSE, AllowAsyncRingRotate, ForceSyncPresent))
                {
                    Context->DefaultFbFrontDirty = FALSE;
                    return !SaveFrontColor || Ps4OglSaveFrontColor(Context, TargetHdc);
                }
            }
        }
        else
        {
            BOOL UseAsyncSubmit = FALSE;
            BOOL RotateRing = FALSE;

            if (!ForceSyncPresent && Ps4OglEnsureTargetBo(Context))
            {
                BOOL CapsAsync =
                    ((Context->GpuInfo.Caps & PS4GPU_CAP_ASYNC_PRESENT) != 0) &&
                    !Context->AsyncPresentUnsupported;
                if (CapsAsync)
                {
                    if (AllowAsyncRingRotate)
                    {
                        UseAsyncSubmit = (Context->TargetRingCount > 1u);
                        RotateRing = UseAsyncSubmit;
                    }
                    else
                    {
                        /* Single-buffer GL_FRONT: async non-rotating present with 2-frame pacing. */
                        UseAsyncSubmit = TRUE;
                        RotateRing = FALSE;
                    }
                }
            }

            Ps4OglFlushHwBatch(Context, !UseAsyncSubmit);
            if (Context->HwRenderedToBo && !Context->SwDirty &&
                Ps4OglTryDirectHwPresent(Context, TargetHdc, FALSE, UseAsyncSubmit, RotateRing))
            {
                Context->DefaultFbFrontDirty = FALSE;
                return !SaveFrontColor || Ps4OglSaveFrontColor(Context, TargetHdc);
            }
        }
    }

    Ps4OglSyncHwToBackBuffer(Context);

    if (Context->HwRenderedToBo)
    {
        SetLastError(ERROR_READ_FAULT);
        return FALSE;
    }

    if (Context->BackBuffer == NULL || !Ps4OglPresentPixels(Context, TargetHdc, Context->BackBuffer))
        return FALSE;
    Context->DefaultFbFrontDirty = FALSE;
    return !SaveFrontColor || Ps4OglSaveFrontColor(Context, TargetHdc);
}

static BOOL
Ps4OglPresent(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ HDC TargetHdc)
{
    return Ps4OglPresentEx(Context, TargetHdc, TRUE, FALSE);
}

static VOID
Ps4OglMaybePresentFrontBuffer(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ BOOL WaitIdle)
{
    if (Context == NULL || Context->Hdc == NULL)
        return;
    if (Context->FrontColorDirty)
    {
        if (Ps4OglPresentFrontColor(Context))
            Context->FrontColorDirty = FALSE;
        else
            Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION,
                                  "default front buffer present");
        return;
    }
    if (Ps4OglFboDrawsFrontColor(Context->FboState) ||
        (!Context->DefaultFbFrontDirty &&
        !(Ps4OglIsFrontDrawBuffer(Context) &&
          (Context->HwVertCount > 0 ||
           Context->MappedBatchActive ||
           Context->PendingHwClear))))
    {
        return;
    }
    Ps4OglPresentEx(Context, Context->Hdc, FALSE, WaitIdle);
}

static BOOL
Ps4OglGetHwDrawFlags(
    _In_opt_ const PS4OGL_NATIVE_STATE *State,
    _In_ BOOL IsGl3,
    _Out_opt_ PULONG OutFlags)
{
    ULONG Flags = 0;

    if (OutFlags != NULL)
        *OutFlags = 0;
    if (State == NULL)
        return FALSE;
    if (State->RenderMode != GL_RENDER || State->InsideDisplayList)
        return FALSE;
    if (State->Color.DrawBuffer != GL_BACK && State->Color.DrawBuffer != GL_FRONT)
        return FALSE;
    if (State->Color.ColorMask != 0x0Fu)
        return FALSE;

    if (State->Color.BlendEnabled)
    {
        if (State->Color.BlendEquationRgb != GL_FUNC_ADD ||
            State->Color.BlendEquationAlpha != GL_FUNC_ADD ||
            State->Color.BlendSrcAlpha != State->Color.BlendSrc ||
            State->Color.BlendDstAlpha != State->Color.BlendDst)
        {
            return FALSE;
        }
        if (State->Color.BlendSrc == GL_SRC_ALPHA &&
            State->Color.BlendDst == GL_ONE_MINUS_SRC_ALPHA)
        {
            Flags |= PS4GPU_DRAW_FLAG_ALPHA_BLEND;
        }
        else
        {
            return FALSE;
        }
    }

    if (State->Color.AlphaEnabled ||
        State->Color.ColorLogicOpEnabled ||
        State->Color.IndexLogicOpEnabled)
    {
        return FALSE;
    }

    if (State->Depth.Test ||
        State->Stencil.Enabled ||
        State->Scissor.Enabled ||
        State->Transform.AnyClip)
    {
        return FALSE;
    }

    if (!IsGl3)
    {
        if (State->Light.Enabled ||
            State->Fog.Enabled)
        {
            return FALSE;
        }
    }

    if (State->Polygon.CullFlag ||
        State->Polygon.Unfilled ||
        State->Polygon.OffsetAny ||
        State->Polygon.SmoothFlag ||
        State->Polygon.StippleFlag)
    {
        return FALSE;
    }

    if (OutFlags != NULL)
        *OutFlags = Flags;
    return TRUE;
}

static BOOL
Ps4OglNeedsViewportTransform(
    _In_ const PS4OGL_CONTEXT *Context)
{
    const PS4OGL_NATIVE_STATE *Native = &Context->Native;
    if (Context->Width == 0 || Context->Height == 0)
        return FALSE;
    if (Native->Viewport.Width <= 0 || Native->Viewport.Height <= 0)
        return FALSE;
    return !(Native->Viewport.X == 0 &&
             Native->Viewport.Y == 0 &&
             (ULONG)Native->Viewport.Width == Context->Width &&
             (ULONG)Native->Viewport.Height == Context->Height);
}

static PPS4GPU_VERTEX
Ps4OglBeginHwDrawVertices(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG VertexCount,
    _In_ ULONG DesiredFlags,
    _In_reads_opt_(16) const GLfloat *MvpMatrix,
    _In_ BOOL UseHw,
    _Out_opt_ BOOL *OutGpuMvpActive)
{
    BOOL WantGpuMvp = FALSE;
    float EffectiveMvp[16];
    ULONG Bytes;

    if (OutGpuMvpActive != NULL)
        *OutGpuMvpActive = FALSE;

    if (Context == NULL || VertexCount < 3u)
        return NULL;
    if (!Ps4OglSatisfyQueuedSync(Context))
        return NULL;

    Context->PendingDraw.Active = FALSE;

    if (!UseHw)
    {
        Ps4OglSyncHwToBackBuffer(Context);
        if (!Ps4OglEnsureHwVertCapacity(Context, VertexCount))
            return NULL;

        Context->PendingDraw.Active = TRUE;
        Context->PendingDraw.SwRaster = TRUE;
        Context->PendingDraw.DirectMapped = FALSE;
        Context->PendingDraw.GpuMvpActive = FALSE;
        Context->PendingDraw.SavedWriteOffset = 0;
        Context->PendingDraw.ReservedVerts = VertexCount;
        Context->PendingDraw.BatchOffset = 0;
        Context->PendingDraw.DesiredFlags = DesiredFlags;
        Context->Gl3PendingSwRaster = TRUE;
        return &Context->HwVerts[0];
    }

    if (MvpMatrix != NULL && Ps4OglCanUseGpuMvp(Context))
    {
        WantGpuMvp = TRUE;
        Ps4OglFoldViewportIntoMvp(Context, MvpMatrix, EffectiveMvp);
    }

    /* Prefer zero-copy direct emission into user-mapped GTT VertexUploadBo ring. */
    if (!Context->Gfx3dDrawBoUnsupported &&
        VertexCount <= PS4GPU_GFX3D_MAX_BO_VERTICES)
    {
        Bytes = VertexCount * (ULONG)sizeof(PS4GPU_VERTEX);
        if (Ps4OglEnsureVertexUploadBo(Context, Bytes) &&
            Context->VertexUploadUserVa != NULL)
        {
            if (Context->HwVertCount > 0)
            {
                Ps4OglFlushHwBatch(Context, FALSE);
                if (WantGpuMvp && !Ps4OglCanUseGpuMvp(Context))
                    WantGpuMvp = FALSE;
            }

            if (!Context->Gfx3dDrawBoUnsupported && Context->VertexUploadUserVa != NULL)
            {
                if (Context->MappedBatchActive)
                {
                    BOOL Compatible =
                        (Context->MappedBatchFlags == DesiredFlags) &&
                        (Context->MappedBatchUseMvp == WantGpuMvp) &&
                        (!WantGpuMvp ||
                         memcmp(Context->MappedBatchMvp, EffectiveMvp, sizeof(EffectiveMvp)) == 0);

                    if (Compatible &&
                        Context->MappedBatchCount + VertexCount <= PS4GPU_GFX3D_MAX_BO_VERTICES &&
                        Context->VertexUploadBoWriteOffset + Bytes <= Context->VertexUploadBoSizeBytes)
                    {
                        if (!Ps4OglWaitVertexRingRange(Context, Context->VertexUploadBoWriteOffset, Bytes))
                            return NULL;
                        Context->PendingDraw.Active = TRUE;
                        Context->PendingDraw.SwRaster = FALSE;
                        Context->PendingDraw.DirectMapped = TRUE;
                        Context->PendingDraw.GpuMvpActive = WantGpuMvp;
                        Context->PendingDraw.SavedWriteOffset = Context->VertexUploadBoWriteOffset;
                        Context->PendingDraw.ReservedVerts = VertexCount;
                        Context->PendingDraw.BatchOffset = Context->MappedBatchOffset;
                        Context->PendingDraw.DesiredFlags = DesiredFlags;
                        if (WantGpuMvp)
                            CopyMemory(Context->PendingDraw.EffectiveMvp, EffectiveMvp, sizeof(EffectiveMvp));
                        Context->Gl3PendingSwRaster = FALSE;
                        if (OutGpuMvpActive != NULL)
                            *OutGpuMvpActive = WantGpuMvp;
                        return (PPS4GPU_VERTEX)((PUCHAR)Context->VertexUploadUserVa +
                                                Context->VertexUploadBoWriteOffset);
                    }

                    Ps4OglFlushHwBatch(Context, FALSE);
                    if (WantGpuMvp && !Ps4OglCanUseGpuMvp(Context))
                        WantGpuMvp = FALSE;
                }

                if (!Context->Gfx3dDrawBoUnsupported && Context->VertexUploadUserVa != NULL)
                {
                    ULONG AllocOffset;

                    if (!Ps4OglAllocVertexRingSpace(Context, Bytes, 64u, &AllocOffset))
                        return NULL;
                    Context->PendingDraw.Active = TRUE;
                    Context->PendingDraw.SwRaster = FALSE;
                    Context->PendingDraw.DirectMapped = TRUE;
                    Context->PendingDraw.GpuMvpActive = WantGpuMvp;
                    Context->PendingDraw.SavedWriteOffset = Context->VertexUploadBoWriteOffset;
                    Context->PendingDraw.ReservedVerts = VertexCount;
                    Context->PendingDraw.BatchOffset = AllocOffset;
                    Context->PendingDraw.DesiredFlags = DesiredFlags;
                    if (WantGpuMvp)
                        CopyMemory(Context->PendingDraw.EffectiveMvp, EffectiveMvp, sizeof(EffectiveMvp));
                    Context->Gl3PendingSwRaster = FALSE;
                    if (OutGpuMvpActive != NULL)
                        *OutGpuMvpActive = WantGpuMvp;
                    return (PPS4GPU_VERTEX)((PUCHAR)Context->VertexUploadUserVa + AllocOffset);
                }
            }
        }
    }

    /* Fallback: stage into CPU HwVerts (used when BO_MAP is unavailable or draw > 65536 verts). */
    if (Context->MappedBatchActive)
    {
        Ps4OglFlushHwBatch(Context, FALSE);
        if (WantGpuMvp && !Ps4OglCanUseGpuMvp(Context))
            WantGpuMvp = FALSE;
    }

    if (Context->Gfx3dDrawBoUnsupported)
        WantGpuMvp = FALSE;

    if (Context->HwVertCount > 0 &&
        (Context->HwBatchFlags != DesiredFlags ||
         Context->HwBatchUseMvp != WantGpuMvp ||
         (WantGpuMvp && memcmp(Context->HwBatchMvp, EffectiveMvp, sizeof(EffectiveMvp)) != 0)))
    {
        Ps4OglFlushHwBatch(Context, FALSE);
        if (WantGpuMvp && !Ps4OglCanUseGpuMvp(Context))
            WantGpuMvp = FALSE;
    }

    if (!Ps4OglEnsureHwVertCapacity(Context, Context->HwVertCount + VertexCount))
        return NULL;

    Context->PendingDraw.Active = TRUE;
    Context->PendingDraw.SwRaster = FALSE;
    Context->PendingDraw.DirectMapped = FALSE;
    Context->PendingDraw.GpuMvpActive = WantGpuMvp;
    Context->PendingDraw.SavedWriteOffset = 0;
    Context->PendingDraw.ReservedVerts = VertexCount;
    Context->PendingDraw.BatchOffset = 0;
    Context->PendingDraw.DesiredFlags = DesiredFlags;
    if (WantGpuMvp)
        CopyMemory(Context->PendingDraw.EffectiveMvp, EffectiveMvp, sizeof(EffectiveMvp));
    Context->Gl3PendingSwRaster = FALSE;
    if (OutGpuMvpActive != NULL)
        *OutGpuMvpActive = WantGpuMvp;
    return &Context->HwVerts[Context->HwVertCount];
}

static BOOL
Ps4OglCommitHwDrawVertices(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG VertexCount)
{
    PS4OGL_PENDING_DRAW Draw;
    ULONG TriVerts;
    ULONG I;

    if (Context == NULL || !Context->PendingDraw.Active)
    {
        if (Context != NULL)
            Context->Gl3PendingSwRaster = FALSE;
        return FALSE;
    }

    Draw = Context->PendingDraw;
    Context->PendingDraw.Active = FALSE;
    Context->Gl3PendingSwRaster = FALSE;

    TriVerts = VertexCount - (VertexCount % 3u);
    if (TriVerts < 3u || TriVerts > Draw.ReservedVerts)
        return FALSE;

    if (Draw.SwRaster)
    {
        if (Ps4OglNeedsViewportTransform(Context))
        {
            for (I = 0; I < TriVerts; I++)
                Ps4OglApplyViewportToClip(Context, &Context->HwVerts[I]);
        }
        for (I = 0; I + 2u < TriVerts; I += 3u)
        {
            Ps4OglSoftwareRasterizeClipTriangle(Context,
                                                &Context->HwVerts[I + 0u],
                                                &Context->HwVerts[I + 1u],
                                                &Context->HwVerts[I + 2u],
                                                FALSE);
        }
        return TRUE;
    }

    if (Draw.DirectMapped)
    {
        ULONG WriteStart = Context->MappedBatchActive ? Draw.SavedWriteOffset : Draw.BatchOffset;
        PPS4GPU_VERTEX Dst = (PPS4GPU_VERTEX)((PUCHAR)Context->VertexUploadUserVa + WriteStart);

        if (!Draw.GpuMvpActive && Ps4OglNeedsViewportTransform(Context))
        {
            for (I = 0; I < TriVerts; I++)
                Ps4OglApplyViewportToClip(Context, &Dst[I]);
        }

        if (Context->MappedBatchActive)
        {
            Context->MappedBatchCount += TriVerts;
        }
        else
        {
            Context->MappedBatchActive = TRUE;
            Context->MappedBatchOffset = Draw.BatchOffset;
            Context->MappedBatchCount = TriVerts;
            Context->MappedBatchFlags = Draw.DesiredFlags;
            Context->MappedBatchUseMvp = Draw.GpuMvpActive;
            if (Draw.GpuMvpActive)
                CopyMemory(Context->MappedBatchMvp, Draw.EffectiveMvp, sizeof(Draw.EffectiveMvp));
        }

        Context->VertexUploadBoWriteOffset = WriteStart + TriVerts * (ULONG)sizeof(PS4GPU_VERTEX);
        return TRUE;
    }

    if (!Draw.GpuMvpActive && Ps4OglNeedsViewportTransform(Context))
    {
        ULONG Base = Context->HwVertCount;
        for (I = 0; I < TriVerts; I++)
            Ps4OglApplyViewportToClip(Context, &Context->HwVerts[Base + I]);
    }

    Context->HwBatchFlags = Draw.DesiredFlags;
    Context->HwBatchUseMvp = Draw.GpuMvpActive;
    if (Draw.GpuMvpActive)
        CopyMemory(Context->HwBatchMvp, Draw.EffectiveMvp, sizeof(Draw.EffectiveMvp));
    Context->HwVertCount += TriVerts;
    return TRUE;
}

PPS4GPU_VERTEX
Ps4OglBeginClipVerticesEx(
    _In_ ULONG VertexCount,
    _In_reads_opt_(16) const GLfloat *MvpMatrix,
    _Out_ BOOL *OutGpuMvpActive)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    ULONG DesiredFlags = 0;
    BOOL UseHw;

    if (OutGpuMvpActive != NULL)
        *OutGpuMvpActive = FALSE;

    if (Context == NULL || VertexCount < 3u)
        return NULL;

    UseHw = Context->HasHwGfx3d &&
            Ps4OglGetHwDrawFlags(&Context->Native, TRUE, &DesiredFlags);

    return Ps4OglBeginHwDrawVertices(Context,
                                     VertexCount,
                                     DesiredFlags,
                                     MvpMatrix,
                                     UseHw,
                                     OutGpuMvpActive);
}

BOOL
Ps4OglCommitClipVerticesEx(
    _In_ ULONG VertexCount)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    return Ps4OglCommitHwDrawVertices(Context, VertexCount);
}

PPS4GPU_VERTEX
Ps4OglBeginClipVertices(
    _In_ ULONG VertexCount)
{
    BOOL UnusedGpuMvp = FALSE;
    return Ps4OglBeginClipVerticesEx(VertexCount, NULL, &UnusedGpuMvp);
}

BOOL
Ps4OglCommitClipVertices(
    _In_ ULONG VertexCount)
{
    return Ps4OglCommitClipVerticesEx(VertexCount);
}

BOOL
Ps4OglSubmitGl3ClipTriangles(
    _In_reads_(VertexCount) const PS4GPU_VERTEX *Vertices,
    _In_ ULONG VertexCount)
{
    ULONG TriVerts = VertexCount - (VertexCount % 3u);
    PPS4GPU_VERTEX Dst;

    if (Vertices == NULL || TriVerts < 3u)
        return FALSE;

    Dst = Ps4OglBeginClipVertices(TriVerts);
    if (Dst == NULL)
        return FALSE;

    CopyMemory(Dst, Vertices, (SIZE_T)TriVerts * sizeof(PS4GPU_VERTEX));
    return Ps4OglCommitClipVertices(TriVerts);
}

/* =========================================================================
 * Stage 3 Hardware EX2 Draw & FBO Host Callbacks
 * ========================================================================= */

static PPS4OGL_CONTEXT
Ps4OglResolveHostContext(
    _In_opt_ PVOID Ctx)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL && Ctx != NULL)
        Context = Ps4OglValidateContext((DHGLRC)Ctx);
    return Context;
}

static PPS4KMT_DEVICE
Ps4OglFboHost_GetKmtDevice(
    _In_opt_ PVOID Ctx)
{
    PPS4OGL_CONTEXT Context;

    if (Ctx != NULL)
    {
        PPS4OGL_SHARED_STATE Shared = (PPS4OGL_SHARED_STATE)Ctx;
        if (Shared->Signature == PS4OGL_SHARED_SIGNATURE)
            return Shared->KmtDevice;
    }

    Context = Ps4OglResolveHostContext(Ctx);
    return (Context != NULL) ? Context->KmtDevice : NULL;
}

static BOOL
Ps4OglFboHost_GetDefaultFb(
    _In_opt_ PVOID Ctx,
    _Out_ PPS4OGL_HW_SURFACE_DESC OutDesc)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context == NULL || OutDesc == NULL)
        return FALSE;

    ZeroMemory(OutDesc, sizeof(*OutDesc));
    Ps4OglRefreshDrawable(Context);
    if (!Context->HasHwGfx3d || !Ps4OglEnsureTargetBo(Context))
        return FALSE;

    if (Context->SwDirty)
    {
        if (Ps4OglUploadBackBufferToBo(Context))
        {
            Context->SwDirty = FALSE;
            Context->HwRenderedToBo = TRUE;
        }
    }

    if (Context->TargetSlotNeedsWait)
        Ps4OglWaitTargetSlotReady(Context, Context->ActiveTargetSlot);

    OutDesc->BoHandle = Context->TargetBoHandle;
    OutDesc->Width = Context->TargetBoWidth;
    OutDesc->Height = Context->TargetBoHeight;
    OutDesc->PitchPixels = Context->TargetBoPitchPixels;
    OutDesc->IsDefaultFb = TRUE;
    OutDesc->InternalFormat = Ps4OglIsFramebufferSrgbEnabled()
        ? GL_SRGB8_ALPHA8
        : GL_RGBA8;
    if (Context->ActiveTargetSlot < Context->TargetRingCount)
    {
        const PS4OGL_TARGET_SLOT *Slot = &Context->TargetRing[Context->ActiveTargetSlot];
        if (Slot->LastFenceRing == PS4GPU_RING_SDMA0 && Slot->LastSdmaFence != 0ULL)
        {
            OutDesc->LastFence = Slot->LastSdmaFence;
            OutDesc->LastFenceRing = PS4GPU_RING_SDMA0;
        }
        else if (Slot->LastGfxFence != 0ULL)
        {
            OutDesc->LastFence = Slot->LastGfxFence;
            OutDesc->LastFenceRing = PS4GPU_RING_GFX;
        }
        else if (Slot->LastSdmaFence != 0ULL)
        {
            OutDesc->LastFence = Slot->LastSdmaFence;
            OutDesc->LastFenceRing = PS4GPU_RING_SDMA0;
        }
        else
        {
            OutDesc->LastFence = 0ULL;
            OutDesc->LastFenceRing = PS4GPU_RING_GFX;
        }
    }
    else
    {
        OutDesc->LastFence = Context->LastHwFence;
        OutDesc->LastFenceRing = PS4GPU_RING_GFX;
    }
    return (OutDesc->BoHandle != 0u);
}

static VOID
Ps4OglFboHost_FlushDefaultFb(
    _In_opt_ PVOID Ctx,
    _In_ BOOL WaitIdle)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context == NULL)
        return;

    Ps4OglFlushHwBatch(Context, WaitIdle);
    if (WaitIdle && Context->KmtDevice != NULL)
    {
        Ps4OglWaitTargetSlotReady(Context, Context->ActiveTargetSlot);
        Ps4OglWaitFrontPresentFences(Context);
        if (Context->LastHwFence != 0ULL)
        {
            Ps4KmtWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, Context->LastHwFence, 2000u, NULL);
            Ps4OglOnGfxIdle(Context);
        }
    }
}

static const ULONG *
Ps4OglFboHost_GetDefaultColorReadback(PVOID Ctx, ULONG *Width, ULONG *Height)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);

    if (Context == NULL || !Ps4OglRefreshDrawable(Context))
        return NULL;
    Ps4OglSyncHwToBackBuffer(Context);
    if (Context->HwRenderedToBo || Context->PendingHwClear ||
        Context->HwVertCount != 0u || Context->MappedBatchActive)
        return NULL;

    *Width = Context->Width;
    *Height = Context->Height;
    return Context->BackBuffer;
}

static BOOL
Ps4OglFboHost_GetFrontColorReadback(
    PVOID Ctx, PPS4OGL_HW_SURFACE_DESC Desc, const ULONG **Pixels)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    const PS4OGL_TARGET_SLOT *Slot;

    if (Context == NULL || !Ps4OglRefreshDrawable(Context))
        return FALSE;

    ZeroMemory(Desc, sizeof(*Desc));
    Desc->Width = Context->Width;
    Desc->Height = Context->Height;
    Desc->InternalFormat = Ps4OglIsFramebufferSrgbEnabled()
        ? GL_SRGB8_ALPHA8
        : GL_RGBA8;
    Desc->IsDefaultFb = TRUE;
    *Pixels = NULL;
    if (!Ps4OglFrontColorMatchesDrawable(Context))
        return TRUE;

    if (!Context->FrontColorOnGpu)
    {
        *Pixels = Context->FrontColorPixels;
        return TRUE;
    }

    Slot = &Context->TargetRing[Context->FrontColorSlot];
    Desc->BoHandle = Slot->BoHandle;
    Desc->PitchPixels = Context->TargetBoPitchPixels;
    Desc->LastFenceRing = Slot->LastFenceRing;
    Desc->LastFence = Slot->LastFenceRing == PS4GPU_RING_GFX ? Slot->LastGfxFence : Slot->LastSdmaFence;
    return TRUE;
}

static BOOL
Ps4OglFboHost_GetFrontDrawFb(PVOID Ctx, PPS4OGL_HW_SURFACE_DESC Desc)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    const ULONG *Pixels;
    ULONG Slot;

    if (!Context || !Ps4OglRefreshDrawable(Context) || !Ps4OglEnsureTargetBo(Context) ||
        Context->TargetRingCount < 2u ||
        !Ps4OglFboHost_GetFrontColorReadback(Ctx, Desc, &Pixels))
        return FALSE;
    if (Desc->BoHandle != 0u)
        return TRUE;

    Slot = (Context->ActiveTargetSlot + 1u) % Context->TargetRingCount;
    if (!Ps4OglUploadDrawableColorToSlot(Context, Slot, Pixels))
        return FALSE;

    Context->FrontColorHdc = Context->Hdc;
    Context->FrontColorWindow = Context->Hwnd;
    Context->FrontColorSlot = Slot;
    Context->FrontColorOnGpu = TRUE;
    Desc->BoHandle = Context->TargetRing[Slot].BoHandle;
    Desc->PitchPixels = Context->TargetBoPitchPixels;
    return TRUE;
}

static BOOL
Ps4OglFboHost_GetDefaultDrawFb(PVOID Ctx, PPS4OGL_HW_SURFACE_DESC Desc)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context && Ps4OglFboDrawsFrontColor(Context->FboState))
        return Ps4OglFboHost_GetFrontDrawFb(Ctx, Desc);
    return Ps4OglFboHost_GetDefaultFb(Ctx, Desc);
}

static VOID
Ps4OglFboHost_MarkDefaultFbReadUsed(PVOID Ctx, BOOL Front, ULONGLONG Fence, ULONG Ring);

static VOID
Ps4OglFboHost_MarkDefaultFbHwDirty(
    _In_opt_ PVOID Ctx,
    _In_ BOOL Front,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context == NULL)
        return;

    if (Front)
    {
        Context->FrontColorDirty = TRUE;
        Context->DefaultFbFrontDirty = FALSE;
        Ps4OglFboHost_MarkDefaultFbReadUsed(Ctx, TRUE, Fence, Ring);
        return;
    }

    Context->PendingHwClear = FALSE;
    Context->HwRenderedToBo = TRUE;
    Context->SwDirty = FALSE;
    if (Ps4OglIsFrontDrawBuffer(Context))
        Context->DefaultFbFrontDirty = TRUE;
    Ps4OglFboHost_MarkDefaultFbReadUsed(Ctx, FALSE, Fence, Ring);
}

static VOID
Ps4OglFboHost_MarkDefaultFbReadUsed(
    _In_opt_ PVOID Ctx,
    _In_ BOOL Front,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    ULONG Slot;
    if (Context == NULL || Fence == 0ULL)
        return;

    if (Front && !Context->FrontColorOnGpu)
        return;
    Slot = Front ? Context->FrontColorSlot : Context->ActiveTargetSlot;

    if (Ring == PS4GPU_RING_GFX)
    {
        if (Fence > Context->LastHwFence)
            Context->LastHwFence = Fence;
        if (Slot < Context->TargetRingCount)
        {
            Context->TargetRing[Slot].LastGfxFence = Fence;
            Context->TargetRing[Slot].LastFenceRing = PS4GPU_RING_GFX;
        }
    }
    else if (Ring == PS4GPU_RING_SDMA0 && Slot < Context->TargetRingCount)
    {
        Context->TargetRing[Slot].LastSdmaFence = Fence;
        Context->TargetRing[Slot].LastFenceRing = PS4GPU_RING_SDMA0;
    }
}

static VOID
Ps4OglFboHost_RecordFence(
    _In_ PVOID HostContext,
    _In_ ULONGLONG Fence,
    _In_ ULONG Ring)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    if (Context == NULL || Context->SharedState != HostContext)
        return;
    if (Ring == PS4GPU_RING_GFX && Fence > Context->LastHwFence)
        Context->LastHwFence = Fence;
    if (Ring == PS4GPU_RING_SDMA0 && Fence > Context->LastGlSdmaFence)
        Context->LastGlSdmaFence = Fence;
}

static BOOL
Ps4OglSubmitDefaultDepthClearNow(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ BOOL ClearDepth,
    _In_ BOOL ClearStencil,
    _In_ GLfloat DepthVal,
    _In_ GLuint StencilVal,
    _In_ BOOL UseScissor,
    _In_ LONG ScLeft,
    _In_ LONG ScTop,
    _In_ LONG ScRight,
    _In_ LONG ScBottom)
{
    PS4GPU_ESCAPE_GFX3D_PROG_DRAW Req;

    if (Context == NULL || Context->KmtDevice == NULL || Context->DefaultDepthBoHandle == 0u ||
        (!ClearDepth && !ClearStencil))
    {
        return FALSE;
    }

    ZeroMemory(&Req, sizeof(Req));
    Req.DsvBoHandle = Context->DefaultDepthBoHandle;
    Req.Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Req.Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Req.Cmd.Op = PS4_3D_OP_CLEAR_DSV;
    Req.Cmd.Size = (ULONG)sizeof(PS4_WDDM_3D_CMD);
    Req.Cmd.DsvAddress = 0ULL;
    Req.Cmd.DsvFormat = (ULONG)PS4_3D_FMT_D24_UNORM_S8_UINT;
    Req.Cmd.DsvWidth = Context->DefaultDepthBoWidth;
    Req.Cmd.DsvHeight = Context->DefaultDepthBoHeight;
    Req.Cmd.DsvPitchBytes = Context->DefaultDepthBoPitchPixels * 4u;
    Req.Cmd.ClearDepth = DepthVal;
    Req.Cmd.ClearStencil = StencilVal & 0xFFu;
    Req.Cmd.ClearFlags = (ClearDepth ? PS4_3D_CLEAR_DEPTH : 0UL) |
                         (ClearStencil ? PS4_3D_CLEAR_STENCIL : 0UL);
    if (UseScissor)
    {
        Req.Cmd.DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
        Req.Cmd.ScissorLeft = ScLeft;
        Req.Cmd.ScissorTop = ScTop;
        Req.Cmd.ScissorRight = ScRight;
        Req.Cmd.ScissorBottom = ScBottom;
    }

    if (!NT_SUCCESS(Ps4KmtGfx3dProgDraw(Context->KmtDevice, &Req)))
        return FALSE;

    if (Req.Fence > Context->LastHwFence)
        Context->LastHwFence = Req.Fence;
    return TRUE;
}

static BOOL
Ps4OglEnsureDefaultDepthBo(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchPixels,
    _In_ BOOL SkipInitialClear)
{
    ULONGLONG NeededBytes;
    PS4KMT_BO Bo;
    LONG Status;

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL ||
        Width == 0u || Height == 0u)
    {
        return FALSE;
    }

    if (PitchPixels < 64u || (PitchPixels & 7u) != 0u)
        PitchPixels = (Width + 63u) & ~63u;
    if (PitchPixels < 64u)
        PitchPixels = 64u;

    if (Context->DefaultDepthBoHandle != 0u &&
        Context->DefaultDepthBoWidth == Width &&
        Context->DefaultDepthBoHeight == Height &&
        Context->DefaultDepthBoPitchPixels == PitchPixels)
    {
        return TRUE;
    }

    if (Context->DefaultDepthBoHandle != 0u)
    {
        if (Context->LastHwFence != 0ULL)
        {
            Ps4KmtWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, Context->LastHwFence, 2000, NULL);
            Ps4OglOnGfxIdle(Context);
        }
        Ps4KmtBoDestroy(Context->KmtDevice, Context->DefaultDepthBoHandle);
        Context->DefaultDepthBoHandle = 0u;
    }

    NeededBytes = Ps4OglStencilPlaneOffset(PitchPixels, Height) +
                  (ULONGLONG)PitchPixels * ((Height + 7ULL) & ~7ULL);
    if (NeededBytes < 4096ULL)
        NeededBytes = 4096ULL;

    ZeroMemory(&Bo, sizeof(Bo));
    Status = Ps4KmtBoCreate(Context->KmtDevice,
                            NeededBytes,
                            4096ULL,
                            PS4GPU_BO_DOMAIN_VRAM,
                            PS4GPU_BO_FLAG_ZERO_INIT |
                            (Context->CoreProfile ? PS4GPU_BO_FLAG_CPU_ACCESS : 0u),
                            &Bo);
    if (!NT_SUCCESS(Status) || Bo.Handle == 0u)
    {
        ZeroMemory(&Bo, sizeof(Bo));
        Status = Ps4KmtBoCreate(Context->KmtDevice,
                                NeededBytes,
                                4096ULL,
                                PS4GPU_BO_DOMAIN_GTT,
                                PS4GPU_BO_FLAG_ZERO_INIT,
                                &Bo);
        if (!NT_SUCCESS(Status) || Bo.Handle == 0u)
            return FALSE;
    }

    Context->DefaultDepthBoHandle = Bo.Handle;
    Context->DefaultDepthBoWidth = Width;
    Context->DefaultDepthBoHeight = Height;
    Context->DefaultDepthBoPitchPixels = PitchPixels;
    Context->DefaultDepthBoSizeBytes = (ULONG)Bo.ActualSize;

    /* OpenGL default depth buffer starts at 1.0, stencil at 0. */
    if (!SkipInitialClear &&
        !Ps4OglSubmitDefaultDepthClearNow(Context, TRUE, TRUE, 1.0f, 0u, FALSE, 0, 0, 0, 0))
    {
        Ps4KmtBoDestroy(Context->KmtDevice, Context->DefaultDepthBoHandle);
        Context->DefaultDepthBoHandle = 0u;
        return FALSE;
    }
    return TRUE;
}

static BOOL
Ps4OglFlushDefaultDepthClear(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    if (Context == NULL || (!Context->PendingHwDepthClear && !Context->PendingHwStencilClear))
        return TRUE;

    if (!Ps4OglSubmitDefaultDepthClearNow(Context,
                                          Context->PendingHwDepthClear,
                                          Context->PendingHwStencilClear,
                                          Context->PendingClearDepth,
                                          Context->PendingClearStencil,
                                          FALSE, 0, 0, 0, 0))
    {
        return FALSE;
    }
    Context->PendingHwDepthClear = FALSE;
    Context->PendingHwStencilClear = FALSE;
    return TRUE;
}

static BOOL
Ps4OglFboHost_GetDefaultDepthStencil(PVOID Ctx, PPS4OGL_HW_SURFACE_DESC Desc)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);

    if (!Context || !Ps4OglRefreshDrawableForHdc(Context, NULL) ||
        !Ps4OglEnsureDefaultDepthBo(Context, Context->Width, Context->Height, 0,
                                    Context->PendingHwDepthClear && Context->PendingHwStencilClear) ||
        !Ps4OglFlushDefaultDepthClear(Context))
    {
        return FALSE;
    }

    ZeroMemory(Desc, sizeof(*Desc));
    Desc->BoHandle = Context->DefaultDepthBoHandle;
    Desc->Width = Context->DefaultDepthBoWidth;
    Desc->Height = Context->DefaultDepthBoHeight;
    Desc->PitchPixels = Context->DefaultDepthBoPitchPixels;
    Desc->InternalFormat = GL_DEPTH24_STENCIL8;
    Desc->IsDepthStencil = TRUE;
    Desc->IsDefaultFb = TRUE;
    Desc->LastFence = Context->LastHwFence;
    Desc->LastFenceRing = PS4GPU_RING_GFX;
    return TRUE;
}

static VOID
Ps4OglHandleDefaultDepthClear(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ BOOL ClearDepth,
    _In_ BOOL ClearStencil,
    _In_ GLfloat DepthVal,
    _In_ GLuint StencilVal)
{
    PPS4OGL_NATIVE_STATE Native;
    BOOL UseScissor = FALSE;
    LONG ScLeft = 0, ScTop = 0, ScRight = 0, ScBottom = 0;
    PS4OGL_HW_SURFACE_DESC DefDesc;

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL)
        return;
    Native = &Context->Native;

    {
        UCHAR StencilMask = (UCHAR)Native->Stencil.WriteMask;
        if (ClearDepth && !Native->Depth.Mask)
            ClearDepth = FALSE;
        if (ClearStencil && StencilMask == 0u)
            ClearStencil = FALSE;
        if (ClearStencil && StencilMask != 0xFFu)
        {
            LONGLONG Left = 0, Top = 0, Right, Bottom;
            GLenum Error;
            if (!Ps4OglFboHost_GetDefaultDepthStencil(Context, &DefDesc))
                goto failed;
            Right = DefDesc.Width;
            Bottom = DefDesc.Height;
            if (Native->Scissor.Enabled)
            {
                Left = max(0, Native->Scissor.X);
                Right = min(Right, (LONGLONG)Native->Scissor.X + Native->Scissor.Width);
                Top = max(0, Bottom - ((LONGLONG)Native->Scissor.Y + Native->Scissor.Height));
                Bottom = min(Bottom, Bottom - (LONGLONG)Native->Scissor.Y);
            }
            if (Left < Right && Top < Bottom)
            {
                Error = Ps4OglFboClearMaskedStencil(Context->FboState, &DefDesc,
                            (ULONG)Left, (ULONG)Top, (ULONG)Right, (ULONG)Bottom,
                            (UCHAR)StencilVal, StencilMask);
                if (Error != GL_NO_ERROR)
                {
                    Ps4OglNativeSetError(Native, Error, "default stencil clear");
                    return;
                }
            }
            ClearStencil = FALSE;
        }
        if (!ClearDepth && !ClearStencil)
            return;
        if (Native->Scissor.Enabled)
            UseScissor = TRUE;
    }

    if (!UseScissor && Context->DefaultDepthBoHandle == 0u)
    {
        /* Defer BO allocation until a shader/draw actually uses the default depth buffer. */
        if (ClearDepth)
        {
            Context->PendingHwDepthClear = TRUE;
            Context->PendingClearDepth = DepthVal;
        }
        if (ClearStencil)
        {
            Context->PendingHwStencilClear = TRUE;
            Context->PendingClearStencil = StencilVal & 0xFFu;
        }
        return;
    }

    ZeroMemory(&DefDesc, sizeof(DefDesc));
    if (!Ps4OglFboHost_GetDefaultFb(Context, &DefDesc))
        goto failed;

    if (!Ps4OglEnsureDefaultDepthBo(Context, DefDesc.Width, DefDesc.Height,
                                    DefDesc.PitchPixels,
                                    (!UseScissor && ClearDepth && ClearStencil)))
    {
        goto failed;
    }

    if (UseScissor)
    {
        LONGLONG X0 = Native->Scissor.X;
        LONGLONG Y0 = Native->Scissor.Y;
        LONGLONG X1 = X0 + Native->Scissor.Width;
        LONGLONG Y1 = Y0 + Native->Scissor.Height;

        if (X0 < 0) X0 = 0;
        if (Y0 < 0) Y0 = 0;
        if (X1 > (GLint)DefDesc.Width) X1 = (GLint)DefDesc.Width;
        if (Y1 > (GLint)DefDesc.Height) Y1 = (GLint)DefDesc.Height;
        if (X1 <= X0 || Y1 <= Y0)
            return;

        /* Default FB memory is top-down: invert GL Y */
        ScLeft = (LONG)X0;
        ScRight = (LONG)X1;
        ScTop = (LONG)DefDesc.Height - (LONG)Y1;
        ScBottom = (LONG)DefDesc.Height - (LONG)Y0;

        /* Flush any prior full-screen pending depth/stencil clear before partial clear */
        if (!Ps4OglFlushDefaultDepthClear(Context) ||
            !Ps4OglSubmitDefaultDepthClearNow(Context, ClearDepth, ClearStencil,
                                              DepthVal, StencilVal,
                                              TRUE, ScLeft, ScTop, ScRight, ScBottom))
        {
            goto failed;
        }
    }
    else
    {
        if (!Ps4OglSubmitDefaultDepthClearNow(Context, ClearDepth, ClearStencil,
                                              DepthVal, StencilVal,
                                              FALSE, 0, 0, 0, 0))
        {
            goto failed;
        }
        if (ClearDepth)
            Context->PendingHwDepthClear = FALSE;
        if (ClearStencil)
            Context->PendingHwStencilClear = FALSE;
    }
    return;

failed:
    if (Context->CoreProfile)
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "default depth/stencil clear");
}

static VOID
Ps4OglFboHost_GetClearColor(
    _In_opt_ PVOID Ctx,
    _Out_ PULONG OutArgb,
    _Out_writes_(4) GLfloat OutLinear[4])
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);

    *OutArgb = Context != NULL ? Context->ClearColorArgb : 0xFF000000u;
    if (Context)
        memcpy(OutLinear, Context->Native.Color.ClearColor, 4u * sizeof(GLfloat));
    else
        ZeroMemory(OutLinear, 4u * sizeof(GLfloat));
}

static VOID
Ps4OglFboHost_GetClearDepthStencil(
    _In_opt_ PVOID Ctx,
    _Out_ GLfloat *OutDepth,
    _Out_ GLuint *OutStencil,
    _Out_ BOOL *OutDepthMask,
    _Out_ ULONG *OutStencilWriteMask)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    PPS4OGL_NATIVE_STATE Native = Context != NULL ? &Context->Native : NULL;

    if (OutDepth != NULL)
        *OutDepth = (Native != NULL) ? (GLfloat)Native->Depth.Clear : 1.0f;
    if (OutStencil != NULL)
        *OutStencil = (Native != NULL) ? (GLuint)(Native->Stencil.Clear & 0xFFu) : 0u;
    if (OutDepthMask != NULL)
        *OutDepthMask = (Native != NULL) ? (Native->Depth.Mask != GL_FALSE) : TRUE;
    if (OutStencilWriteMask != NULL)
        *OutStencilWriteMask = (Native != NULL) ? (ULONG)(Native->Stencil.WriteMask & 0xFFu) : 0xFFu;
}

static VOID
Ps4OglFboHost_ClearDefaultDepthStencil(
    _In_opt_ PVOID Ctx,
    _In_ BOOL ClearDepth,
    _In_ BOOL ClearStencil,
    _In_ GLfloat DepthVal,
    _In_ GLuint StencilVal)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context != NULL)
        Ps4OglHandleDefaultDepthClear(Context, ClearDepth, ClearStencil, DepthVal, StencilVal);
}

static VOID
Ps4OglFboHost_GetViewport(
    _In_opt_ PVOID Ctx,
    _Out_ GLint *OutX,
    _Out_ GLint *OutY,
    _Out_ GLsizei *OutW,
    _Out_ GLsizei *OutH)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context != NULL)
    {
        *OutX = Context->Native.Viewport.X;
        *OutY = Context->Native.Viewport.Y;
        *OutW = Context->Native.Viewport.Width;
        *OutH = Context->Native.Viewport.Height;
    }
    else
    {
        *OutX = 0;
        *OutY = 0;
        *OutW = (Context != NULL) ? (GLsizei)Context->Width : 0;
        *OutH = (Context != NULL) ? (GLsizei)Context->Height : 0;
    }
}

static BOOL
Ps4OglFboHost_GetScissor(
    _In_opt_ PVOID Ctx,
    _Out_ GLint *OutX,
    _Out_ GLint *OutY,
    _Out_ GLsizei *OutW,
    _Out_ GLsizei *OutH)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context != NULL && Context->Native.Scissor.Enabled)
    {
        *OutX = Context->Native.Scissor.X;
        *OutY = Context->Native.Scissor.Y;
        *OutW = Context->Native.Scissor.Width;
        *OutH = Context->Native.Scissor.Height;
        return TRUE;
    }
    *OutX = 0;
    *OutY = 0;
    *OutW = 0;
    *OutH = 0;
    return FALSE;
}

static ULONG
Ps4OglFboHost_GetColorMask(
    _In_opt_ PVOID Ctx,
    _In_ GLuint Index)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context != NULL && Context->HasIndexedColorMasks && Index != 0u)
        return Context->ExtraColorMasks[Index - 1u];
    return Ps4OglGetHwColorMask(Context != NULL ? &Context->Native : NULL);
}

ULONG
Ps4OglGetDrawBufferColorMask(GLuint Index)
{
    return Ps4OglFboHost_GetColorMask(Ps4OglCurrentContext(), Index);
}

static BOOL
Ps4OglFboHost_IsPboBound(
    _In_opt_ PVOID Ctx,
    _In_ BOOL IsUnpack)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context == NULL || Context->Gl3State == NULL)
        return FALSE;
    return Ps4OglGl3IsPboBound(Context->Gl3Input, IsUnpack);
}

static UCHAR *
Ps4OglFboHost_GetPboPtr(
    _In_opt_ PVOID Ctx,
    _In_ BOOL IsUnpack,
    _In_ SIZE_T Offset,
    _In_ SIZE_T Size)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context == NULL || Context->Gl3State == NULL)
        return NULL;
    return Ps4OglGl3GetPboPtr(Context->Gl3Input, IsUnpack, Offset, Size);
}

static VOID
Ps4OglFboHost_SetError(PVOID Ctx, GLenum Error, LPCSTR Where)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    if (Context != NULL)
        Ps4OglNativeSetError(&Context->Native, Error, Where);
}

static BOOL
Ps4OglFboHost_SatisfyServerSync(PVOID Ctx)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    return Context != NULL && Ps4OglSatisfyQueuedSync(Context);
}

static BOOL
Ps4OglFboHost_SubmitQuadEx2(
    _In_opt_ PVOID Ctx,
    _In_ const PS4OGL_HW_SURFACE_DESC *Dst,
    _In_opt_ const PS4OGL_HW_SURFACE_DESC *Src,
    _In_reads_(VertexCount) const PS4GPU_VERTEX *Verts,
    _In_ ULONG VertexCount,
    _In_ ULONG ExtraFlags,
    _In_ ULONG ScissorX,
    _In_ ULONG ScissorY,
    _In_ ULONG ScissorW,
    _In_ ULONG ScissorH,
    _Out_opt_ PULONGLONG OutFence)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2 Req;
    ULONG Bytes;
    ULONG UploadOffset;
    LONG Status;

    if (OutFence != NULL)
        *OutFence = 0ULL;

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL ||
        Dst == NULL || Dst->BoHandle == 0u || Verts == NULL || VertexCount < 3u ||
        Dst->BaseRow != 0u || (Src != NULL && Src->BaseRow != 0u) ||
        VertexCount > PS4GPU_GFX3D_MAX_BO_VERTICES)
    {
        return FALSE;
    }
    if (!Ps4OglSatisfyQueuedSync(Context))
        return FALSE;

    if (Dst->IsDefaultFb)
    {
        BOOL CoversFull = (ScissorX == 0u && ScissorY == 0u &&
                           ScissorW >= Dst->Width && ScissorH >= Dst->Height);
        if (Context->HwVertCount > 0u || Context->MappedBatchActive ||
            (Context->PendingHwClear && !CoversFull))
        {
            Ps4OglFlushHwBatch(Context, FALSE);
        }
    }
    else if (Context->MappedBatchActive)
    {
        /* Must flush open DefaultFb mapped batch before allocating from shared VertexUploadBo ring. */
        Ps4OglFlushHwBatch(Context, FALSE);
    }

    Bytes = VertexCount * (ULONG)sizeof(PS4GPU_VERTEX);
    if (!Ps4OglEnsureVertexUploadBo(Context, Bytes))
        return FALSE;

    if (!Ps4OglAllocVertexRingSpace(Context, Bytes, 256u, &UploadOffset))
        return FALSE;
    if (Context->VertexUploadUserVa != NULL)
    {
        CopyMemory((PUCHAR)Context->VertexUploadUserVa + UploadOffset, Verts, Bytes);
        MemoryBarrier();
    }
    else
    {
        Status = Ps4KmtBoWrite(Context->KmtDevice,
                               Context->VertexUploadBoHandle,
                               (ULONGLONG)UploadOffset,
                               Verts,
                               Bytes);
        if (!NT_SUCCESS(Status))
            return FALSE;
    }

    ZeroMemory(&Req, sizeof(Req));
    Req.TargetBoHandle = Dst->BoHandle;
    Req.TargetWidth = Dst->Width;
    Req.TargetHeight = Dst->Height;
    Req.TargetPitchPixels = Dst->PitchPixels;
    Req.VertexBoHandle = Context->VertexUploadBoHandle;
    Req.VertexCount = VertexCount;
    Req.VertexBoOffset = (ULONGLONG)UploadOffset;
    Req.ColorMask = 0x0Fu;
    Req.Flags = ExtraFlags;

    if (Src != NULL && Src->BoHandle != 0u)
    {
        Req.TextureBoHandle = Src->BoHandle;
        Req.TextureWidth = Src->Width;
        Req.TextureHeight = Src->Height;
        Req.TexturePitchPixels = Src->PitchPixels;
        Req.Flags |= PS4GPU_DRAW_FLAG_TEXTURED;
    }

    if (ScissorW > 0u && ScissorH > 0u)
    {
        Req.ScissorX = ScissorX;
        Req.ScissorY = ScissorY;
        Req.ScissorWidth = ScissorW;
        Req.ScissorHeight = ScissorH;
        Req.Flags |= PS4GPU_DRAW_FLAG_SCISSOR;
    }

    Status = Ps4KmtGfx3dDrawBoEx2(Context->KmtDevice, &Req);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Context->VertexUploadBoWriteOffset = UploadOffset + Bytes;
    if (Req.Fence != 0ULL)
    {
        Ps4OglMarkVertexRingRangeFence(Context, UploadOffset, Bytes, Req.Fence);
        if (Req.Fence > Context->LastHwFence)
            Context->LastHwFence = Req.Fence;
    }

    Context->HwDrawCalls++;
    Context->HwTriangles += ((Req.Flags & PS4GPU_DRAW_FLAG_TRIANGLE_STRIP) != 0u)
        ? (VertexCount - 2u)
        : (VertexCount / 3u);

    if (OutFence != NULL)
        *OutFence = Req.Fence;
    return TRUE;
}

PPS4OGL_FBO_STATE
Ps4OglGetCurrentFboState(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    return (Context != NULL) ? Context->FboState : NULL;
}

VOID
Ps4OglOnActiveTextureUnitChanged(
    _In_ ULONG TextureUnit)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context != NULL && Context->FboState != NULL)
        Ps4OglFboSetActiveTextureUnit(Context->FboState, TextureUnit);
}

VOID
Ps4OglFlushHwForSync(
    _In_ BOOL WaitIdle)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL)
        return;

    if (Context->FboState != NULL)
    {
        PS4OGL_HW_SURFACE_DESC DrawSurf;
        Ps4OglFboFlushDrawPendingClear(Context->FboState);
        if (Ps4OglFboGetDrawBinding(Context->FboState) != 0u &&
            Ps4OglFboGetDrawSurface(Context->FboState, &DrawSurf) &&
            DrawSurf.LastFence != 0ULL)
        {
            if (DrawSurf.LastFenceRing == PS4GPU_RING_GFX &&
                DrawSurf.LastFence > Context->LastHwFence)
            {
                Context->LastHwFence = DrawSurf.LastFence;
            }
            if (WaitIdle && Context->KmtDevice != NULL &&
                DrawSurf.LastFenceRing != PS4GPU_RING_GFX)
            {
                Ps4KmtWaitFence(Context->KmtDevice,
                                DrawSurf.LastFenceRing,
                                DrawSurf.LastFence,
                                2000u,
                                NULL);
            }
        }
    }

    Ps4OglFlushHwBatch(Context, WaitIdle);
    if (WaitIdle && Context->KmtDevice != NULL)
    {
        Ps4OglWaitTargetSlotReady(Context, Context->ActiveTargetSlot);
        Ps4OglWaitFrontPresentFences(Context);
        if (Context->LastHwFence != 0ULL)
        {
            LONG Status = Ps4KmtWaitFence(Context->KmtDevice, PS4GPU_RING_GFX, Context->LastHwFence, 2000u, NULL);
            if (NT_SUCCESS(Status))
                Ps4OglOnGfxIdle(Context);
        }
    }
}

VOID
Ps4OglCaptureSyncPoint(
    _Out_ PS4OGL_SYNC_POINT *Point)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    ZeroMemory(Point, sizeof(*Point));
    if (Context == NULL)
        return;
    Ps4OglFlushHwForSync(FALSE);
    Point->GfxFence = Context->LastHwFence;
    Point->SdmaFence = Context->LastGlSdmaFence;
}

static LONG
Ps4OglWaitSyncRing(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ ULONG Ring,
    _In_ ULONGLONG Fence,
    _In_ ULONGLONG StartMs,
    _In_ ULONGLONG BudgetMs)
{
    if (Fence == 0ULL)
        return STATUS_SUCCESS;
    if (Context->KmtDevice == NULL)
        return STATUS_DEVICE_NOT_READY;

    for (;;)
    {
        ULONGLONG Elapsed = BudgetMs != 0ULL ? GetTickCount64() - StartMs : 0ULL;
        ULONGLONG Remaining = (Elapsed < BudgetMs) ? BudgetMs - Elapsed : 0ULL;
        ULONG Slice = (ULONG)min(Remaining, 1000ULL);
        ULONGLONG Completed = 0ULL;
        LONG Status = Ps4KmtWaitFence(Context->KmtDevice, Ring, Fence, Slice, &Completed);

        if (Status == STATUS_SUCCESS && Completed < Fence)
            Completed = Fence;
        if (Ring == PS4GPU_RING_GFX && Completed != 0ULL)
            Ps4OglOnGfxFenceCompleted(Context, Completed);
        if (Ring == PS4GPU_RING_SDMA0 && Completed >= Context->LastGlSdmaFence)
            Context->LastGlSdmaFence = 0ULL;

        if (Completed >= Fence)
            return STATUS_SUCCESS;
        if (Status != STATUS_IO_TIMEOUT && Status != STATUS_TIMEOUT)
            return Status;
        if (Remaining <= Slice)
            return STATUS_IO_TIMEOUT;
    }
}

GLenum
Ps4OglWaitSyncPoint(
    _In_ const PS4OGL_SYNC_POINT *Point,
    _In_ GLuint64 TimeoutNs)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    ULONGLONG BudgetMs = TimeoutNs / 1000000ULL + ((TimeoutNs % 1000000ULL) != 0ULL);
    ULONGLONG StartMs = BudgetMs != 0ULL ? GetTickCount64() : 0ULL;
    LONG Status;

    if (Context == NULL)
        return GL_WAIT_FAILED;
    Status = Ps4OglWaitSyncRing(Context, PS4GPU_RING_GFX, Point->GfxFence, StartMs, BudgetMs);
    if (Status == STATUS_SUCCESS)
        Status = Ps4OglWaitSyncRing(Context, PS4GPU_RING_SDMA0, Point->SdmaFence, StartMs, BudgetMs);

    if (Status == STATUS_SUCCESS)
        return GL_CONDITION_SATISFIED;
    if (Status == STATUS_IO_TIMEOUT)
        return GL_TIMEOUT_EXPIRED;
    return GL_WAIT_FAILED;
}

BOOL
Ps4OglQueueSyncPoint(
    _In_ const PS4OGL_SYNC_POINT *Point)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL || Point == NULL)
        return FALSE;
    if (Context->PendingServerSync)
    {
        if (Point->GfxFence > Context->PendingSyncPoint.GfxFence)
            Context->PendingSyncPoint.GfxFence = Point->GfxFence;
        if (Point->SdmaFence > Context->PendingSyncPoint.SdmaFence)
            Context->PendingSyncPoint.SdmaFence = Point->SdmaFence;
    }
    else
        Context->PendingSyncPoint = *Point;
    Context->PendingServerSync = TRUE;
    return TRUE;
}

static BOOL
Ps4OglSatisfyQueuedSync(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    LONG Status;

    if (Context == NULL || !Context->PendingServerSync)
        return TRUE;
    for (;;)
    {
        ULONGLONG StartMs = GetTickCount64();
        Status = Ps4OglWaitSyncRing(
            Context, PS4GPU_RING_GFX, Context->PendingSyncPoint.GfxFence, StartMs, 1000u);
        if (Status == STATUS_IO_TIMEOUT || Status == STATUS_TIMEOUT)
            continue;
        if (Status != STATUS_SUCCESS)
            break;

        StartMs = GetTickCount64();
        Status = Ps4OglWaitSyncRing(
            Context, PS4GPU_RING_SDMA0, Context->PendingSyncPoint.SdmaFence, StartMs, 1000u);
        if (Status == STATUS_IO_TIMEOUT || Status == STATUS_TIMEOUT)
            continue;
        break;
    }
    if (Status != STATUS_SUCCESS)
    {
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "queued glWaitSync");
        return FALSE;
    }
    Context->PendingServerSync = FALSE;
    ZeroMemory(&Context->PendingSyncPoint, sizeof(Context->PendingSyncPoint));
    return TRUE;
}

BOOL
Ps4OglDefaultFbNeedsDrawEx(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PPS4OGL_NATIVE_STATE Native;

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL)
        return FALSE;
    if (Context->FboState != NULL && Ps4OglFboGetDrawBinding(Context->FboState) != 0u)
        return TRUE;

    Native = &Context->Native;
    if (Native->RenderMode != GL_RENDER || Native->InsideDisplayList)
        return FALSE;

    if (Ps4OglFboDrawsFrontColor(Context->FboState) ||
        Ps4OglFboDefaultColorWritesDisabled(Context->FboState))
        return TRUE;

    if (Native->Depth.Test || Native->Stencil.Enabled || Native->Color.AlphaEnabled ||
        Native->Color.ColorLogicOpEnabled || Native->Transform.AnyClip ||
        Native->Polygon.CullFlag || Native->Polygon.Unfilled)
    {
        return FALSE;
    }

    if (Native->Scissor.Enabled)
        return TRUE;
    if (Ps4OglGetHwColorMask(Native) != 0x0Fu)
        return TRUE;
    if (Native->Color.BlendEnabled &&
        Native->Color.BlendSrc == GL_ONE &&
        Native->Color.BlendDst == GL_ZERO)
    {
        return TRUE;
    }
    if (Ps4OglNeedsViewportTransform(Context))
        return TRUE;

    return FALSE;
}

/* The fixed-function EX2 packets hard-code BGRA8 for the target and the texture. */
static BOOL
Ps4OglRefuseFloatDrawEx(
    _In_ PPS4OGL_CONTEXT Context,
    _In_ const PS4OGL_HW_SURFACE_DESC *Dst,
    _In_ BOOL Textured,
    _In_ ULONG TextureUnit)
{
    PS4OGL_HW_SURFACE_DESC Tex;

    if (Ps4OglFboFloatFormat(Dst->InternalFormat, NULL) == PS4_3D_FMT_UNKNOWN &&
        !(Textured && Context->FboState != NULL &&
          Ps4OglFboGetBoundTexture2D(Context->FboState, TextureUnit, &Tex) &&
          Ps4OglFboFloatFormat(Tex.InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN))
        return FALSE;
    Ps4OglFboHost_SetError(Context, GL_INVALID_OPERATION, "fallback draw with a float image");
    return TRUE;
}

PPS4GPU_VERTEX
Ps4OglBeginGl3DrawEx(
    _In_ ULONG VertexCount,
    _In_opt_ const GLfloat *MvpMatrix,
    _In_ BOOL Textured,
    _In_ ULONG TextureUnit,
    _In_ ULONG ExtraFlags,
    _Out_ PPS4OGL_GL3_DRAW_EX_TOKEN OutToken)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PPS4OGL_NATIVE_STATE Native;
    PS4OGL_HW_SURFACE_DESC Dst;
    PS4OGL_HW_SURFACE_DESC Tex;
    BOOL HasTex = FALSE;
    BOOL IsStrip = ((ExtraFlags & PS4GPU_DRAW_FLAG_TRIANGLE_STRIP) != 0u);
    ULONG BaseFlags = ExtraFlags;
    ULONG HwColorMask = 0x0Fu;
    ULONG ScX = 0u, ScY = 0u, ScW = 0u, ScH = 0u;
    LONG VpX = 0, VpY = 0;
    ULONG VpW = 0u, VpH = 0u;
    BOOL UseCustomVp = FALSE;
    ULONG MaxBoVerts;
    ULONG Bytes;
    ULONG UploadOffset;

    if (OutToken == NULL)
        return NULL;

    ZeroMemory(OutToken, sizeof(*OutToken));

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL ||
        VertexCount < 3u)
    {
        return NULL;
    }
    if (!Ps4OglSatisfyQueuedSync(Context))
        return NULL;

    MaxBoVerts = IsStrip
        ? (PS4GPU_GFX3D_MAX_BO_VERTICES & ~1u)
        : (PS4GPU_GFX3D_MAX_BO_VERTICES - (PS4GPU_GFX3D_MAX_BO_VERTICES % 3u));
    if (VertexCount > MaxBoVerts)
        return NULL;

    Native = &Context->Native;
    if (Native->RenderMode != GL_RENDER || Native->InsideDisplayList)
        return NULL;

    if (Ps4OglFboDefaultColorWritesDisabled(Context->FboState))
    {
        OutToken->NoOp = TRUE;
        return NULL;
    }

    ZeroMemory(&Dst, sizeof(Dst));
    if (Context->FboState != NULL && Ps4OglFboGetDrawBinding(Context->FboState) != 0u)
    {
        if (!Ps4OglFboGetDrawSurface(Context->FboState, &Dst) || Dst.BoHandle == 0u || Dst.BaseRow != 0u)
            return NULL;
        BaseFlags |= PS4GPU_DRAW_FLAG_Y_UP;
    }
    else
    {
        if (!Ps4OglFboHost_GetDefaultDrawFb(Context, &Dst))
            return NULL;
    }
    if (Ps4OglRefuseFloatDrawEx(Context, &Dst, Textured, TextureUnit))
    {
        OutToken->NoOp = TRUE;
        return NULL;
    }

    if (Native != NULL)
    {
        HwColorMask = Ps4OglGetHwColorMask(Native);
        if (HwColorMask == 0u)
        {
            OutToken->NoOp = TRUE;
            return NULL;
        }
        if (HwColorMask != 0x0Fu)
            BaseFlags |= PS4GPU_DRAW_FLAG_COLOR_MASK;

        if (Native->Color.BlendEnabled)
        {
            if (Native->Color.BlendSrc == GL_SRC_ALPHA &&
                Native->Color.BlendDst == GL_ONE_MINUS_SRC_ALPHA)
            {
                BaseFlags |= PS4GPU_DRAW_FLAG_ALPHA_BLEND;
            }
            else if (Native->Color.BlendSrc == GL_ONE &&
                     Native->Color.BlendDst == GL_ZERO)
            {
                /* Identity blend == opaque write */
            }
            else if (Dst.IsDefaultFb && !Textured)
            {
                return NULL;
            }
            else
            {
                BaseFlags |= PS4GPU_DRAW_FLAG_ALPHA_BLEND;
            }
        }

        if (Dst.IsDefaultFb && !Textured &&
            (Native->Depth.Test || Native->Stencil.Enabled || Native->Color.AlphaEnabled ||
             Native->Color.ColorLogicOpEnabled || Native->Transform.AnyClip ||
             Native->Polygon.CullFlag || Native->Polygon.Unfilled))
        {
            return NULL;
        }

        if (Native->Scissor.Enabled)
        {
            LONGLONG X0 = Native->Scissor.X;
            LONGLONG Y0 = Native->Scissor.Y;
            LONGLONG X1 = X0 + Native->Scissor.Width;
            LONGLONG Y1 = Y0 + Native->Scissor.Height;

            if (X0 < 0) X0 = 0;
            if (Y0 < 0) Y0 = 0;
            if (X1 > (GLint)Dst.Width) X1 = (GLint)Dst.Width;
            if (Y1 > (GLint)Dst.Height) Y1 = (GLint)Dst.Height;
            if (X1 <= X0 || Y1 <= Y0)
            {
                OutToken->NoOp = TRUE;
                return NULL;
            }

            ScX = (ULONG)X0;
            ScW = (ULONG)(X1 - X0);
            ScH = (ULONG)(Y1 - Y0);
            ScY = Dst.IsDefaultFb ? (Dst.Height - (ULONG)Y1) : (ULONG)Y0;
            BaseFlags |= PS4GPU_DRAW_FLAG_SCISSOR;
        }

        if (Native->Viewport.Width <= 0 || Native->Viewport.Height <= 0)
        {
            OutToken->NoOp = TRUE;
            return NULL;
        }

        if (Native->Viewport.X != 0 || Native->Viewport.Y != 0 ||
            (ULONG)Native->Viewport.Width != Dst.Width ||
            (ULONG)Native->Viewport.Height != Dst.Height)
        {
            VpX = Native->Viewport.X;
            VpW = (ULONG)Native->Viewport.Width;
            VpH = (ULONG)Native->Viewport.Height;
            VpY = Dst.IsDefaultFb
                ? ((LONG)Dst.Height - (Native->Viewport.Y + Native->Viewport.Height))
                : Native->Viewport.Y;
            UseCustomVp = TRUE;
            BaseFlags |= PS4GPU_DRAW_FLAG_VIEWPORT;
        }
    }

    Bytes = VertexCount * (ULONG)sizeof(PS4GPU_VERTEX);
    if (!Ps4OglEnsureVertexUploadBo(Context, Bytes) || Context->VertexUploadUserVa == NULL)
        return NULL;

    /* Preserve draw ordering and clear semantics before allocating ring space.
     * Unscissored full-color-mask clears are NOT consumed here; they are fused in
     * Ps4OglCommitGl3DrawEx right before submit so aborted draws never lose a clear. */
    if (Dst.IsDefaultFb)
    {
        if (Context->HwVertCount > 0u || Context->MappedBatchActive ||
            (Context->PendingHwClear &&
             ((BaseFlags & (PS4GPU_DRAW_FLAG_SCISSOR | PS4GPU_DRAW_FLAG_COLOR_MASK)) != 0u)))
        {
            Ps4OglFlushHwBatch(Context, FALSE);
        }
    }
    else
    {
        if (Context->MappedBatchActive)
            Ps4OglFlushHwBatch(Context, FALSE);
        if (Context->FboState != NULL &&
            ((BaseFlags & (PS4GPU_DRAW_FLAG_SCISSOR | PS4GPU_DRAW_FLAG_COLOR_MASK)) != 0u))
        {
            Ps4OglFboFlushDrawPendingClear(Context->FboState);
        }
    }

    ZeroMemory(&Tex, sizeof(Tex));
    if (Textured && Context->FboState != NULL &&
        Ps4OglFboGetBoundTexture2D(Context->FboState, TextureUnit, &Tex) &&
        Tex.BoHandle != 0u)
    {
        HasTex = TRUE;
        BaseFlags |= PS4GPU_DRAW_FLAG_TEXTURED;
        if (Tex.TexNearest)
            BaseFlags |= PS4GPU_DRAW_FLAG_TEX_NEAREST;
        if (Tex.TexRepeat)
            BaseFlags |= PS4GPU_DRAW_FLAG_TEX_REPEAT;
    }
    else
    {
        BaseFlags &= ~PS4GPU_DRAW_FLAG_TEXTURED;
    }

    if (MvpMatrix != NULL)
        BaseFlags |= PS4GPU_DRAW_FLAG_USE_MVP;

    if (!Ps4OglAllocVertexRingSpace(Context, Bytes, 256u, &UploadOffset))
        return NULL;

    OutToken->Req.TargetBoHandle = Dst.BoHandle;
    OutToken->Req.TargetWidth = Dst.Width;
    OutToken->Req.TargetHeight = Dst.Height;
    OutToken->Req.TargetPitchPixels = Dst.PitchPixels;
    OutToken->Req.VertexBoHandle = Context->VertexUploadBoHandle;
    OutToken->Req.VertexCount = VertexCount;
    OutToken->Req.VertexBoOffset = (ULONGLONG)UploadOffset;
    OutToken->Req.ColorMask = HwColorMask;
    OutToken->Req.Flags = BaseFlags;

    if (HasTex)
    {
        OutToken->Req.TextureBoHandle = Tex.BoHandle;
        OutToken->Req.TextureWidth = Tex.Width;
        OutToken->Req.TextureHeight = Tex.Height;
        OutToken->Req.TexturePitchPixels = Tex.PitchPixels;
    }
    if ((BaseFlags & PS4GPU_DRAW_FLAG_SCISSOR) != 0u)
    {
        OutToken->Req.ScissorX = ScX;
        OutToken->Req.ScissorY = ScY;
        OutToken->Req.ScissorWidth = ScW;
        OutToken->Req.ScissorHeight = ScH;
    }
    if (UseCustomVp)
    {
        OutToken->Req.ViewportX = VpX;
        OutToken->Req.ViewportY = VpY;
        OutToken->Req.ViewportWidth = VpW;
        OutToken->Req.ViewportHeight = VpH;
    }
    if (MvpMatrix != NULL)
        CopyMemory(OutToken->Req.Mvp, MvpMatrix, sizeof(OutToken->Req.Mvp));

    OutToken->Active = TRUE;
    OutToken->DstIsDefaultFb = Dst.IsDefaultFb;
    OutToken->HasTex = HasTex;
    OutToken->IsStrip = IsStrip;
    OutToken->TextureUnit = TextureUnit;
    OutToken->UploadOffset = UploadOffset;
    OutToken->ReservedBytes = Bytes;
    OutToken->ReservedVerts = VertexCount;

    return (PPS4GPU_VERTEX)((PUCHAR)Context->VertexUploadUserVa + UploadOffset);
}

BOOL
Ps4OglCommitGl3DrawEx(
    _Inout_ PPS4OGL_GL3_DRAW_EX_TOKEN Token,
    _In_ ULONG ActualVertexCount)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    ULONG SubmitVerts;
    ULONG SubmitBytes;
    LONG Status;

    if (Token == NULL || !Token->Active)
        return FALSE;

    Token->Active = FALSE;

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL)
        return FALSE;

    if (ActualVertexCount > Token->ReservedVerts)
        return FALSE;

    SubmitVerts = Token->IsStrip ? ActualVertexCount : (ActualVertexCount - (ActualVertexCount % 3u));
    if (SubmitVerts < 3u)
        return FALSE;

    /* Fuse deferred clear right before GPU submit when unscissored + full color mask. */
    if ((Token->Req.Flags & (PS4GPU_DRAW_FLAG_SCISSOR | PS4GPU_DRAW_FLAG_COLOR_MASK)) == 0u)
    {
        if (Token->DstIsDefaultFb)
        {
            if (Context->PendingHwClear && !Ps4OglFboDrawsFrontColor(Context->FboState))
            {
                Token->Req.Flags |= PS4GPU_DRAW_FLAG_CLEAR_FIRST;
                Token->Req.ClearColorArgb = Context->PendingClearArgb;
            }
        }
        else if (Context->FboState != NULL)
        {
            ULONG FboClearArgb = 0u;
            if (Ps4OglFboPeekDrawPendingClear(Context->FboState, &FboClearArgb))
            {
                Token->NeedFboClear = TRUE;
                Token->FboClearArgb = FboClearArgb;
                Token->Req.Flags |= PS4GPU_DRAW_FLAG_CLEAR_FIRST;
                Token->Req.ClearColorArgb = FboClearArgb;
            }
        }
    }

    Token->Req.VertexCount = SubmitVerts;
    SubmitBytes = SubmitVerts * (ULONG)sizeof(PS4GPU_VERTEX);

    MemoryBarrier();

    Status = Ps4KmtGfx3dDrawBoEx2(Context->KmtDevice, &Token->Req);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Context->VertexUploadBoWriteOffset = Token->UploadOffset + SubmitBytes;
    if (Token->Req.Fence != 0ULL)
    {
        Ps4OglMarkVertexRingRangeFence(Context, Token->UploadOffset, SubmitBytes, Token->Req.Fence);
        if (Token->Req.Fence > Context->LastHwFence)
            Context->LastHwFence = Token->Req.Fence;
    }

    if (Token->DstIsDefaultFb)
    {
        Ps4OglFboHost_MarkDefaultFbHwDirty(Context, Ps4OglFboDrawsFrontColor(Context->FboState),
                                         Token->Req.Fence, PS4GPU_RING_GFX);
    }
    else if (Context->FboState != NULL)
    {
        if (Token->NeedFboClear)
            Ps4OglFboClearDrawPendingClear(Context->FboState);
        Ps4OglFboMarkDrawSurfaceDirty(Context->FboState, Token->Req.Fence, PS4GPU_RING_GFX);
    }
    if (Token->HasTex && Context->FboState != NULL && Token->Req.Fence != 0ULL)
    {
        Ps4OglFboMarkTextureUsed(Context->FboState, Token->TextureUnit, 0u, 0u, Token->Req.Fence, PS4GPU_RING_GFX);
    }

    Context->HwDrawCalls++;
    Context->HwTriangles += Token->IsStrip ? (SubmitVerts - 2u) : (SubmitVerts / 3u);
    return TRUE;
}

BOOL
Ps4OglSubmitGl3DrawEx(
    _In_reads_(VertexCount) const PS4GPU_VERTEX *Vertices,
    _In_ ULONG VertexCount,
    _In_opt_ const GLfloat *MvpMatrix,
    _In_ BOOL Textured,
    _In_ ULONG TextureUnit,
    _In_ ULONG ExtraFlags)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PPS4OGL_NATIVE_STATE Native;
    PS4OGL_HW_SURFACE_DESC Dst;
    PS4OGL_HW_SURFACE_DESC Tex;
    BOOL HasTex = FALSE;
    BOOL IsStrip = ((ExtraFlags & PS4GPU_DRAW_FLAG_TRIANGLE_STRIP) != 0u);
    ULONG BaseFlags = ExtraFlags;
    ULONG HwColorMask = 0x0Fu;
    ULONG ScX = 0u, ScY = 0u, ScW = 0u, ScH = 0u;
    LONG VpX = 0, VpY = 0;
    ULONG VpW = 0u, VpH = 0u;
    BOOL UseCustomVp = FALSE;
    BOOL NeedClear = FALSE;
    ULONG ClearColorArgb = 0u;
    ULONG Offset = 0u;
    ULONG MaxBoVerts;

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL ||
        Vertices == NULL || VertexCount < 3u)
    {
        return FALSE;
    }
    if (!Ps4OglSatisfyQueuedSync(Context))
        return FALSE;

    Native = &Context->Native;
    if (Native->RenderMode != GL_RENDER || Native->InsideDisplayList)
        return FALSE;

    if (Ps4OglFboDefaultColorWritesDisabled(Context->FboState))
        return TRUE;

    ZeroMemory(&Dst, sizeof(Dst));
    if (Context->FboState != NULL && Ps4OglFboGetDrawBinding(Context->FboState) != 0u)
    {
        if (!Ps4OglFboGetDrawSurface(Context->FboState, &Dst) || Dst.BoHandle == 0u || Dst.BaseRow != 0u)
            return FALSE;
        BaseFlags |= PS4GPU_DRAW_FLAG_Y_UP;
        if (Context->MappedBatchActive)
            Ps4OglFlushHwBatch(Context, FALSE);
    }
    else
    {
        if (!Ps4OglFboHost_GetDefaultDrawFb(Context, &Dst))
            return FALSE;

        /* Preserve exact draw ordering against any buffered default-FB vertices. */
        if (Context->HwVertCount > 0u || Context->MappedBatchActive)
            Ps4OglFlushHwBatch(Context, FALSE);

        NeedClear = Context->PendingHwClear && !Ps4OglFboDrawsFrontColor(Context->FboState);
        ClearColorArgb = Context->PendingClearArgb;
    }
    if (Ps4OglRefuseFloatDrawEx(Context, &Dst, Textured, TextureUnit))
        return TRUE;

    if (Native != NULL)
    {
        HwColorMask = Ps4OglGetHwColorMask(Native);
        if (HwColorMask == 0u)
            return TRUE;
        if (HwColorMask != 0x0Fu)
            BaseFlags |= PS4GPU_DRAW_FLAG_COLOR_MASK;

        if (Native->Color.BlendEnabled)
        {
            if (Native->Color.BlendSrc == GL_SRC_ALPHA &&
                Native->Color.BlendDst == GL_ONE_MINUS_SRC_ALPHA)
            {
                BaseFlags |= PS4GPU_DRAW_FLAG_ALPHA_BLEND;
            }
            else if (Native->Color.BlendSrc == GL_ONE &&
                     Native->Color.BlendDst == GL_ZERO)
            {
                /* Identity blend == opaque write */
            }
            else if (Dst.IsDefaultFb && !Textured)
            {
                /* Default FB untextured exotic blend can fall back to SW rasterizer */
                return FALSE;
            }
            else
            {
                BaseFlags |= PS4GPU_DRAW_FLAG_ALPHA_BLEND;
            }
        }

        if (Dst.IsDefaultFb && !Textured &&
            (Native->Depth.Test || Native->Stencil.Enabled || Native->Color.AlphaEnabled ||
             Native->Color.ColorLogicOpEnabled || Native->Transform.AnyClip ||
             Native->Polygon.CullFlag || Native->Polygon.Unfilled))
        {
            return FALSE;
        }

        if (Native->Scissor.Enabled)
        {
            LONGLONG X0 = Native->Scissor.X;
            LONGLONG Y0 = Native->Scissor.Y;
            LONGLONG X1 = X0 + Native->Scissor.Width;
            LONGLONG Y1 = Y0 + Native->Scissor.Height;

            if (X0 < 0) X0 = 0;
            if (Y0 < 0) Y0 = 0;
            if (X1 > (GLint)Dst.Width) X1 = (GLint)Dst.Width;
            if (Y1 > (GLint)Dst.Height) Y1 = (GLint)Dst.Height;
            if (X1 <= X0 || Y1 <= Y0)
                return TRUE;

            ScX = (ULONG)X0;
            ScW = (ULONG)(X1 - X0);
            ScH = (ULONG)(Y1 - Y0);
            ScY = Dst.IsDefaultFb ? (Dst.Height - (ULONG)Y1) : (ULONG)Y0;
            BaseFlags |= PS4GPU_DRAW_FLAG_SCISSOR;
        }

        if (Native->Viewport.Width <= 0 || Native->Viewport.Height <= 0)
            return TRUE;

        if (Native->Viewport.X != 0 || Native->Viewport.Y != 0 ||
            (ULONG)Native->Viewport.Width != Dst.Width ||
            (ULONG)Native->Viewport.Height != Dst.Height)
        {
            VpX = Native->Viewport.X;
            VpW = (ULONG)Native->Viewport.Width;
            VpH = (ULONG)Native->Viewport.Height;
            VpY = Dst.IsDefaultFb
                ? ((LONG)Dst.Height - (Native->Viewport.Y + Native->Viewport.Height))
                : Native->Viewport.Y;
            UseCustomVp = TRUE;
            BaseFlags |= PS4GPU_DRAW_FLAG_VIEWPORT;
        }
    }

    if (Dst.IsDefaultFb)
    {
        if (NeedClear &&
            ((BaseFlags & (PS4GPU_DRAW_FLAG_SCISSOR | PS4GPU_DRAW_FLAG_COLOR_MASK)) != 0u))
        {
            /* Flush unclipped full-screen clear before drawing with scissor/colormask. */
            Ps4OglFlushHwBatch(Context, FALSE);
            NeedClear = FALSE;
        }
    }
    else if (Context->FboState != NULL)
    {
        if ((BaseFlags & (PS4GPU_DRAW_FLAG_SCISSOR | PS4GPU_DRAW_FLAG_COLOR_MASK)) != 0u)
        {
            Ps4OglFboFlushDrawPendingClear(Context->FboState);
        }
        else if (Ps4OglFboPeekDrawPendingClear(Context->FboState, &ClearColorArgb))
        {
            NeedClear = TRUE;
        }
    }

    ZeroMemory(&Tex, sizeof(Tex));
    if (Textured && Context->FboState != NULL &&
        Ps4OglFboGetBoundTexture2D(Context->FboState, TextureUnit, &Tex) &&
        Tex.BoHandle != 0u)
    {
        HasTex = TRUE;
        BaseFlags |= PS4GPU_DRAW_FLAG_TEXTURED;
        if (Tex.TexNearest)
            BaseFlags |= PS4GPU_DRAW_FLAG_TEX_NEAREST;
        if (Tex.TexRepeat)
            BaseFlags |= PS4GPU_DRAW_FLAG_TEX_REPEAT;
    }
    else
    {
        BaseFlags &= ~PS4GPU_DRAW_FLAG_TEXTURED;
    }

    if (MvpMatrix != NULL)
        BaseFlags |= PS4GPU_DRAW_FLAG_USE_MVP;

    MaxBoVerts = IsStrip
        ? (PS4GPU_GFX3D_MAX_BO_VERTICES & ~1u)
        : (PS4GPU_GFX3D_MAX_BO_VERTICES - (PS4GPU_GFX3D_MAX_BO_VERTICES % 3u));

    while (Offset < VertexCount)
    {
        ULONG Remaining = VertexCount - Offset;
        ULONG ChunkVerts = (Remaining > MaxBoVerts) ? MaxBoVerts : Remaining;
        ULONG ChunkBytes;
        ULONG UploadOffset;
        PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2 Req;
        LONG Status;

        if (!IsStrip)
        {
            ChunkVerts -= (ChunkVerts % 3u);
            if (ChunkVerts < 3u)
                break;
        }
        else if (ChunkVerts < 3u)
        {
            break;
        }
        else if (Remaining > MaxBoVerts && (ChunkVerts & 1u) != 0u)
        {
            /* Keep intermediate strip chunks even-sized so winding parity is preserved. */
            ChunkVerts--;
        }

        ChunkBytes = ChunkVerts * (ULONG)sizeof(PS4GPU_VERTEX);
        if (!Ps4OglEnsureVertexUploadBo(Context, ChunkBytes))
            return (Offset > 0u);

        if (!Ps4OglAllocVertexRingSpace(Context, ChunkBytes, 256u, &UploadOffset))
            return (Offset > 0u);
        if (Context->VertexUploadUserVa != NULL)
        {
            CopyMemory((PUCHAR)Context->VertexUploadUserVa + UploadOffset,
                       &Vertices[Offset],
                       ChunkBytes);
            MemoryBarrier();
        }
        else
        {
            Status = Ps4KmtBoWrite(Context->KmtDevice,
                                   Context->VertexUploadBoHandle,
                                   (ULONGLONG)UploadOffset,
                                   &Vertices[Offset],
                                   ChunkBytes);
            if (!NT_SUCCESS(Status))
                return (Offset > 0u);
        }

        ZeroMemory(&Req, sizeof(Req));
        Req.TargetBoHandle = Dst.BoHandle;
        Req.TargetWidth = Dst.Width;
        Req.TargetHeight = Dst.Height;
        Req.TargetPitchPixels = Dst.PitchPixels;
        Req.VertexBoHandle = Context->VertexUploadBoHandle;
        Req.VertexCount = ChunkVerts;
        Req.VertexBoOffset = (ULONGLONG)UploadOffset;
        Req.ClearColorArgb = ClearColorArgb;
        Req.ColorMask = HwColorMask;
        Req.Flags = BaseFlags;
        if (NeedClear)
            Req.Flags |= PS4GPU_DRAW_FLAG_CLEAR_FIRST;

        if (HasTex)
        {
            Req.TextureBoHandle = Tex.BoHandle;
            Req.TextureWidth = Tex.Width;
            Req.TextureHeight = Tex.Height;
            Req.TexturePitchPixels = Tex.PitchPixels;
        }
        if ((BaseFlags & PS4GPU_DRAW_FLAG_SCISSOR) != 0u)
        {
            Req.ScissorX = ScX;
            Req.ScissorY = ScY;
            Req.ScissorWidth = ScW;
            Req.ScissorHeight = ScH;
        }
        if (UseCustomVp)
        {
            Req.ViewportX = VpX;
            Req.ViewportY = VpY;
            Req.ViewportWidth = VpW;
            Req.ViewportHeight = VpH;
        }
        if (MvpMatrix != NULL)
            CopyMemory(Req.Mvp, MvpMatrix, sizeof(Req.Mvp));

        Status = Ps4KmtGfx3dDrawBoEx2(Context->KmtDevice, &Req);
        if (!NT_SUCCESS(Status))
            return (Offset > 0u);

        Context->VertexUploadBoWriteOffset = UploadOffset + ChunkBytes;
        if (Req.Fence != 0ULL)
        {
            Ps4OglMarkVertexRingRangeFence(Context, UploadOffset, ChunkBytes, Req.Fence);
            if (Req.Fence > Context->LastHwFence)
                Context->LastHwFence = Req.Fence;
        }

        if (Dst.IsDefaultFb)
        {
            Ps4OglFboHost_MarkDefaultFbHwDirty(Context, Ps4OglFboDrawsFrontColor(Context->FboState),
                                             Req.Fence, PS4GPU_RING_GFX);
        }
        else if (Context->FboState != NULL)
        {
            if (NeedClear)
                Ps4OglFboClearDrawPendingClear(Context->FboState);
            Ps4OglFboMarkDrawSurfaceDirty(Context->FboState, Req.Fence, PS4GPU_RING_GFX);
        }
        NeedClear = FALSE;
        if (HasTex && Context->FboState != NULL && Req.Fence != 0ULL)
        {
            Ps4OglFboMarkTextureUsed(Context->FboState, TextureUnit, 0u, 0u, Req.Fence, PS4GPU_RING_GFX);
        }

        Context->HwDrawCalls++;
        Context->HwTriangles += IsStrip ? (ChunkVerts - 2u) : (ChunkVerts / 3u);
        if (IsStrip && (Offset + ChunkVerts) < VertexCount)
            Offset += (ChunkVerts - 2u);
        else
            Offset += ChunkVerts;
    }

    return TRUE;
}

/* =========================================================================
 * Programmable GFX7 (CIK) Shader Draw Bridge (GLSL -> GCN 1.1)
 * ========================================================================= */

static ULONG
Ps4OglGlBlendFactorToPs43d(GLenum Factor, BOOL NativeConstantAlpha)
{
    switch (Factor)
    {
        case GL_ZERO:                     return PS4_3D_BLEND_ZERO;
        case GL_ONE:                      return PS4_3D_BLEND_ONE;
        case GL_SRC_COLOR:                return PS4_3D_BLEND_SRC_COLOR;
        case GL_ONE_MINUS_SRC_COLOR:      return PS4_3D_BLEND_INV_SRC_COLOR;
        case GL_SRC_ALPHA:                return PS4_3D_BLEND_SRC_ALPHA;
        case GL_ONE_MINUS_SRC_ALPHA:      return PS4_3D_BLEND_INV_SRC_ALPHA;
        case GL_DST_ALPHA:                return PS4_3D_BLEND_DEST_ALPHA;
        case GL_ONE_MINUS_DST_ALPHA:      return PS4_3D_BLEND_INV_DEST_ALPHA;
        case GL_DST_COLOR:                return PS4_3D_BLEND_DEST_COLOR;
        case GL_ONE_MINUS_DST_COLOR:      return PS4_3D_BLEND_INV_DEST_COLOR;
        case GL_SRC_ALPHA_SATURATE:       return PS4_3D_BLEND_SRC_ALPHA_SAT;
        case GL_CONSTANT_COLOR:           return PS4_3D_BLEND_BLEND_FACTOR;
        case GL_ONE_MINUS_CONSTANT_COLOR: return PS4_3D_BLEND_INV_BLEND_FACTOR;
        case GL_CONSTANT_ALPHA:
            return NativeConstantAlpha ? PS4_3D_BLEND_CONSTANT_ALPHA : PS4_3D_BLEND_BLEND_FACTOR;
        case GL_ONE_MINUS_CONSTANT_ALPHA:
            return NativeConstantAlpha ? PS4_3D_BLEND_INV_CONSTANT_ALPHA : PS4_3D_BLEND_INV_BLEND_FACTOR;
        default:                          return PS4_3D_BLEND_ONE;
    }
}

static BOOL
Ps4OglPackProgBlendFactors(PS4_WDDM_3D_CMD *Cmd,
                           GLenum SrcRgb, GLenum DstRgb, GLenum SrcAlpha, GLenum DstAlpha,
                           const GLfloat *Color, BOOL NativeConstantAlpha)
{
    if (Color != NULL)
        CopyMemory(Cmd->BlendFactor, Color, sizeof(Cmd->BlendFactor));
    if (!NativeConstantAlpha && Cmd->BlendOp != PS4_3D_BLEND_OP_MIN && Cmd->BlendOp != PS4_3D_BLEND_OP_MAX &&
        (SrcRgb == GL_CONSTANT_ALPHA || SrcRgb == GL_ONE_MINUS_CONSTANT_ALPHA ||
         DstRgb == GL_CONSTANT_ALPHA || DstRgb == GL_ONE_MINUS_CONSTANT_ALPHA))
    {
        if (SrcRgb == GL_CONSTANT_COLOR || SrcRgb == GL_ONE_MINUS_CONSTANT_COLOR ||
            DstRgb == GL_CONSTANT_COLOR || DstRgb == GL_ONE_MINUS_CONSTANT_COLOR)
            return FALSE;
        Cmd->BlendFactor[0] = Cmd->BlendFactor[1] = Cmd->BlendFactor[2] = Cmd->BlendFactor[3];
    }

    Cmd->SrcBlend = Ps4OglGlBlendFactorToPs43d(SrcRgb, NativeConstantAlpha);
    Cmd->DestBlend = Ps4OglGlBlendFactorToPs43d(DstRgb, NativeConstantAlpha);
    Cmd->SrcBlendAlpha = Ps4OglGlBlendFactorToPs43d(SrcAlpha, NativeConstantAlpha);
    Cmd->DestBlendAlpha = Ps4OglGlBlendFactorToPs43d(DstAlpha, NativeConstantAlpha);
    return TRUE;
}

static ULONG
Ps4OglGlBlendOpToPs43d(GLenum Mode)
{
    switch (Mode)
    {
        case GL_FUNC_ADD:              return PS4_3D_BLEND_OP_ADD;
        case GL_FUNC_SUBTRACT:         return PS4_3D_BLEND_OP_SUBTRACT;
        case GL_FUNC_REVERSE_SUBTRACT: return PS4_3D_BLEND_OP_REV_SUBTRACT;
        case GL_MIN:                   return PS4_3D_BLEND_OP_MIN;
        case GL_MAX:                   return PS4_3D_BLEND_OP_MAX;
        default:                       return PS4_3D_BLEND_OP_ADD;
    }
}

static ULONG
Ps4OglGlCompareFuncToPs43d(GLenum Func)
{
    switch (Func)
    {
        case GL_NEVER:    return PS4_3D_CMP_NEVER;
        case GL_LESS:     return PS4_3D_CMP_LESS;
        case GL_EQUAL:    return PS4_3D_CMP_EQUAL;
        case GL_LEQUAL:   return PS4_3D_CMP_LESS_EQUAL;
        case GL_GREATER:  return PS4_3D_CMP_GREATER;
        case GL_NOTEQUAL: return PS4_3D_CMP_NOT_EQUAL;
        case GL_GEQUAL:   return PS4_3D_CMP_GREATER_EQUAL;
        case GL_ALWAYS:   return PS4_3D_CMP_ALWAYS;
        default:          return PS4_3D_CMP_LESS;
    }
}

static ULONG
Ps4OglGlStencilOpToPs43d(GLenum Op)
{
    switch (Op)
    {
        case GL_KEEP:      return PS4_3D_STENCIL_OP_KEEP;
        case GL_ZERO:      return PS4_3D_STENCIL_OP_ZERO;
        case GL_REPLACE:   return PS4_3D_STENCIL_OP_REPLACE;
        case GL_INCR:      return PS4_3D_STENCIL_OP_INCR_SAT;
        case GL_DECR:      return PS4_3D_STENCIL_OP_DECR_SAT;
        case GL_INVERT:    return PS4_3D_STENCIL_OP_INVERT;
        case GL_INCR_WRAP: return PS4_3D_STENCIL_OP_INCR;
        case GL_DECR_WRAP: return PS4_3D_STENCIL_OP_DECR;
        default:           return PS4_3D_STENCIL_OP_KEEP;
    }
}

static ULONG
Ps4OglGlWrapToPs43d(GLenum Wrap)
{
    switch (Wrap)
    {
        case GL_REPEAT:          return PS4_3D_ADDR_WRAP;
        case GL_MIRRORED_REPEAT: return PS4_3D_ADDR_MIRROR;
        case GL_CLAMP_TO_EDGE:
        case GL_CLAMP:           return PS4_3D_ADDR_CLAMP;
        case GL_CLAMP_TO_BORDER: return PS4_3D_ADDR_BORDER;
        default:                 return PS4_3D_ADDR_CLAMP;
    }
}

static VOID
Ps4OglFillPs43dSampler(
    _In_ const PS4OGL_HW_SAMPLER_DESC *In,
    _Out_ PS4_3D_SAMPLER_DESC *Out)
{
    ULONG Flags = 0UL;

    ZeroMemory(Out, sizeof(*Out));
    if (In->MinFilter == GL_LINEAR ||
        In->MinFilter == GL_LINEAR_MIPMAP_NEAREST ||
        In->MinFilter == GL_LINEAR_MIPMAP_LINEAR)
    {
        Flags |= PS4_3D_SAMP_FILTER_LINEAR_MIN;
    }
    if (In->MagFilter == GL_LINEAR)
        Flags |= PS4_3D_SAMP_FILTER_LINEAR_MAG;
    if (In->MinFilter == GL_NEAREST_MIPMAP_LINEAR ||
        In->MinFilter == GL_LINEAR_MIPMAP_LINEAR)
    {
        Flags |= PS4_3D_SAMP_FILTER_LINEAR_MIP;
    }
    if (In->CompareMode == GL_COMPARE_REF_TO_TEXTURE)
        Flags |= PS4_3D_SAMP_COMPARISON;

    Out->Flags = Flags;
    Out->AddressU = Ps4OglGlWrapToPs43d(In->WrapS);
    Out->AddressV = Ps4OglGlWrapToPs43d(In->WrapT);
    Out->AddressW = Ps4OglGlWrapToPs43d(In->WrapR);
    Out->BorderColor[0] = In->BorderColor[0];
    Out->BorderColor[1] = In->BorderColor[1];
    Out->BorderColor[2] = In->BorderColor[2];
    Out->BorderColor[3] = In->BorderColor[3];
    Out->MipLodBias = In->LodBias;
    Out->MinLod = (In->MinLod < 0.0f) ? 0.0f : In->MinLod;
    Out->MaxLod = (In->MaxLod < 0.0f) ? 0.0f : In->MaxLod;
    Out->ComparisonFunc = Ps4OglGlCompareFuncToPs43d(In->CompareFunc);
}

PVOID
Ps4OglGetCurrentKmtDevice(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    return (Context != NULL) ? (PVOID)Context->KmtDevice : NULL;
}

PPS4KMT_DEVICE
Ps4OglGetOcclusionDevice(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    if (Context == NULL || !Context->CoreProfile || !Context->HasHwGfx3d ||
        (Context->GpuInfo.Caps & PS4GPU_CAP_GFX3D_OCCLUSION) == 0u)
        return NULL;
    return Context->KmtDevice;
}

BOOL
Ps4OglSupportsProvokingVertex(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    return Context != NULL && Context->CoreProfile && Context->HasHwGfx3d &&
           (Context->GpuInfo.Caps & PS4GPU_CAP_GFX3D_PROVOKING_VERTEX) != 0u;
}

BOOL
Ps4OglSupportsMrt(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    return Context != NULL && Context->HasHwGfx3d && (Context->GpuInfo.Caps & PS4GPU_CAP_GFX3D_MRT) != 0u;
}

BOOL
Ps4OglCreateShaderBo(
    _In_reads_bytes_(VsBytes) const VOID *VsCode,
    _In_ ULONG VsBytes,
    _In_reads_bytes_(PsBytes) const VOID *PsCode,
    _In_ ULONG PsBytes,
    _In_ const GLSL_GCN_STAGE_OUT *PsBlend,
    _Out_ PULONG OutBoHandle,
    _Out_ PULONG OutPsOffset,
    _Out_ PULONG OutPsBlendOffset)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    ULONG PsOffset;
    ULONG PsBlendOffset;
    ULONG TotalBytes;
    PS4KMT_BO Bo;
    LONG Status;

    if (OutBoHandle == NULL || OutPsOffset == NULL || OutPsBlendOffset == NULL || PsBlend == NULL)
        return FALSE;
    *OutBoHandle = 0u;
    *OutPsOffset = 0u;
    *OutPsBlendOffset = 0u;

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL ||
        VsCode == NULL || VsBytes == 0u || PsCode == NULL || PsBytes == 0u)
    {
        return FALSE;
    }
    PsOffset = (VsBytes + 255u) & ~255u;
    PsBlendOffset = (PsOffset + PsBytes + 255u) & ~255u;
    TotalBytes = (PsBlendOffset + PsBlend->CodeBytes + 255u) & ~255u;
    if (TotalBytes < 4096u)
        TotalBytes = 4096u;

    ZeroMemory(&Bo, sizeof(Bo));
    Status = Ps4KmtBoCreate(Context->KmtDevice,
                            TotalBytes,
                            4096ULL,
                            PS4GPU_BO_DOMAIN_GTT,
                            PS4GPU_BO_FLAG_CPU_ACCESS,
                            &Bo);
    if (!NT_SUCCESS(Status) || Bo.Handle == 0u)
        return FALSE;

    Status = Ps4KmtBoWrite(Context->KmtDevice, Bo.Handle, 0ULL, VsCode, VsBytes);
    if (NT_SUCCESS(Status))
        Status = Ps4KmtBoWrite(Context->KmtDevice, Bo.Handle, (ULONGLONG)PsOffset, PsCode, PsBytes);
    if (NT_SUCCESS(Status) && PsBlend->CodeBytes != 0u)
        Status = Ps4KmtBoWrite(Context->KmtDevice, Bo.Handle, PsBlendOffset, PsBlend->Code, PsBlend->CodeBytes);

    if (!NT_SUCCESS(Status))
    {
        Ps4KmtBoDestroy(Context->KmtDevice, Bo.Handle);
        return FALSE;
    }

    *OutBoHandle = Bo.Handle;
    *OutPsOffset = PsOffset;
    *OutPsBlendOffset = PsBlend->CodeBytes ? PsBlendOffset : 0u;
    return TRUE;
}

VOID
Ps4OglDestroyShaderBo(
    _In_opt_ PVOID KmtDeviceOpaque,
    _In_ ULONG BoHandle)
{
    PPS4KMT_DEVICE Kmt = (PPS4KMT_DEVICE)KmtDeviceOpaque;

    if (BoHandle == 0u)
        return;
    if (Kmt == NULL)
    {
        PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
        if (Context != NULL)
            Kmt = Context->KmtDevice;
    }
    if (Kmt != NULL)
    {
        Ps4KmtBoDestroy(Kmt, BoHandle);
    }
}

static ULONG
Ps4OglGetProgRtvFormat(const PS4OGL_HW_SURFACE_DESC *Surface, BOOL FramebufferSrgb)
{
    ULONG Float = Ps4OglFboFloatFormat(Surface->InternalFormat, NULL);
    if (Float != PS4_3D_FMT_UNKNOWN)
        return Float;
    if (FramebufferSrgb && Ps4OglFboIsSrgbFormat(Surface->InternalFormat))
        return PS4_3D_FMT_B8G8R8A8_SRGB;
    return Surface->Depth > 1u && (Surface->InternalFormat == GL_RGB || Surface->InternalFormat == GL_RGB8)
        ? PS4_3D_FMT_B8G8R8X8_UNORM : PS4_3D_FMT_B8G8R8A8_UNORM;
}

static BOOL
Ps4OglSnapshotDefaultDepthForReplay(PPS4OGL_CONTEXT Context)
{
    PS4KMT_BO *Scratch = &Context->DefaultDepthReplayBo;
    ULONG Bytes = Context->DefaultDepthBoSizeBytes;
    PS4GPU_ESCAPE_BLT_2D Blt;
    NTSTATUS Status;

    if (Scratch->Handle == 0u || Scratch->ActualSize < Bytes)
    {
        if (Scratch->Handle != 0u)
        {
            if (!NT_SUCCESS(Ps4KmtBoDestroy(Context->KmtDevice, Scratch->Handle)))
                return FALSE;
            ZeroMemory(Scratch, sizeof(*Scratch));
        }
        Status = Ps4KmtBoCreate(Context->KmtDevice, Bytes, 4096ULL, PS4GPU_BO_DOMAIN_VRAM, 0u, Scratch);
        if (!NT_SUCCESS(Status) || Scratch->Handle == 0u)
            return FALSE;
    }

    ZeroMemory(&Blt, sizeof(Blt));
    Blt.BltOp = PS4GPU_BLT_OP_COPY_LINEAR;
    Blt.DstBoHandle = Scratch->Handle;
    Blt.SrcBoHandle = Context->DefaultDepthBoHandle;
    Blt.Width = Bytes;
    Blt.Height = 1u;
    Blt.BytesPerPixel = sizeof(ULONG);
    Status = Ps4KmtBlt2d(Context->KmtDevice, &Blt);
    if (Status != STATUS_SUCCESS && (Status != STATUS_PENDING || Blt.Fence == 0ULL))
        return FALSE;
    Context->LastGlSdmaFence = max(Context->LastGlSdmaFence, Blt.Fence);
    return TRUE;
}

static BOOL
Ps4OglSubmitGl3ProgDrawInternal(
    _In_ const PS4OGL_PROG_DRAW_DESC *Desc,
    _Inout_ PS4OGL_BUFFER_TEXTURE_VIEW *BufferTextures)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PPS4OGL_NATIVE_STATE Native;
    PS4OGL_HW_SURFACE_DESC Dst;
    PS4OGL_HW_SURFACE_DESC Front;
    PS4OGL_HW_SURFACE_DESC Dsv;
    BOOL HasDsv = FALSE;
    ULONG DsvFmt = (ULONG)PS4_3D_FMT_D24_UNORM_S8_UINT;
    ULONG HwColorMask = 0x0Fu;
    BOOL DepthTest = FALSE;
    BOOL DepthWrite = FALSE;
    BOOL StencilOn = FALSE;
    BOOL NeedDsv = FALSE;
    BOOL BlendOn = FALSE;
    BOOL PackedBlend = FALSE;
    BOOL AnyExtraBlend = FALSE;
    BOOL AnyExtraWrite = FALSE;
    BOOL ExtraDefaultFront = FALSE;
    BOOL ExtraDefaultBack = FALSE;
    BOOL FramebufferSrgb;
    BOOL UseMrt;
    BOOL CountOcclusion;
    BOOL BroadcastColor;
    LONGLONG SubmitStarted;
    ULONG TargetWidth = 0u, TargetHeight = 0u;
    ULONG CullMode = PS4_3D_CULL_NONE;
    ULONG DrawFlags = PS4_3D_DRAW_GL_CLIP_Z;
    LONG ScLeft = 0, ScTop = 0, ScRight = 0, ScBottom = 0;
    float VpX, VpY, VpW, VpH, VpMinZ = 0.0f, VpMaxZ = 1.0f;
    ULONG IndexBytes = 0u;
    ULONG Cb0UploadBytes = 0u;
    ULONG VbRelOff = 0u;
    ULONG Cb0RelOff = 0u;
    ULONG UboRelOff[3] = { 0u, 0u, 0u };
    ULONG IbRelOff = 0u;
    ULONG BufferTexRelOff[PS4_3D_MAX_PS_SRVS] = {0};
    ULONG TotalUploadBytes = 0u;
    ULONG RingBase = 0u;
    PS4GPU_ESCAPE_GFX3D_PROG_DRAW Req;
    PS4GPU_ESCAPE_GFX3D_PROG_DRAW Replay;
    PS4GPU_ESCAPE_GFX3D_PROG_MRT MrtReq;
    ULONG S, K;
    LONG Status;

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL ||
        Desc == NULL || Desc->ShaderBoHandle == 0u ||
        Desc->VsCodeBytes == 0u || Desc->PsCodeBytes == 0u)
    {
        return FALSE;
    }
    if (!Ps4OglSatisfyQueuedSync(Context))
        return FALSE;

    UseMrt = Ps4OglSupportsMrt();
    FramebufferSrgb = Ps4OglIsFramebufferSrgbEnabled();
    if (UseMrt)
    {
        ZeroMemory(&MrtReq, sizeof(MrtReq));
        MrtReq.PsExportMask = Desc->PsColorExportMask;
    }
    CountOcclusion = Desc->TrackOcclusion && Ps4OglGl3OcclusionActive(Context->Gl3Input);
    if (Desc->ProvokingVertexLast && Ps4OglSupportsProvokingVertex())
        DrawFlags |= PS4_3D_DRAW_PROVOKING_LAST;
    if ((Context->Gl3CapMask & PS4OGL_CAP_DEPTH_CLAMP) != 0u)
        DrawFlags |= PS4_3D_DRAW_DEPTH_CLIP_DISABLE;

    Native = &Context->Native;
    if (Native->RenderMode != GL_RENDER || Native->InsideDisplayList)
        return FALSE;
    BlendOn = Ps4OglIsDrawBufferBlendEnabled(0u);

    ZeroMemory(&Dst, sizeof(Dst));
    if (Context->FboState != NULL && Ps4OglFboGetDrawBinding(Context->FboState) != 0u)
    {
        if (Ps4OglFboCheckFramebufferStatus(Context->FboState, GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            Ps4OglFboHost_SetError(Context, GL_INVALID_FRAMEBUFFER_OPERATION, "draw");
            return TRUE;
        }
        if (UseMrt)
        {
            if (Ps4OglFboGetDrawSurfaceAt(Context->FboState, 0u, &Dst) && Dst.BoHandle == 0u)
                return FALSE;
        }
        else
        {
            Ps4OglFboGetDrawSurface(Context->FboState, &Dst);
        }
        if (Dst.BoHandle != 0u)
        {
            ULONG Format = Ps4OglGetProgRtvFormat(&Dst, FramebufferSrgb);
            TargetWidth = Dst.Width;
            TargetHeight = Dst.Height;
            PackedBlend = BlendOn && Desc->PsBlendCodeOffset != 0u &&
                          Ps4WddmNeedsPackedBlendExport(Format);
            /* The sparse MRT transport doesn't accept sRGB targets. */
            if (UseMrt && Desc->PsColorExportMask == 1u &&
                (PackedBlend || Format == PS4_3D_FMT_B8G8R8A8_SRGB))
                UseMrt = FALSE;
            if (UseMrt && Ps4OglFboFloatFormat(Dst.InternalFormat, NULL) != PS4_3D_FMT_UNKNOWN)
            {
                /* It doesn't accept float targets either. */
                if ((Desc->PsColorExportMask & ~1u) != 0u)
                {
                    Ps4OglFboHost_SetError(Context, GL_INVALID_OPERATION, "draw several outputs to a float target");
                    return TRUE;
                }
                if (Desc->PsColorExportMask != 0u)
                    UseMrt = FALSE;
                else
                    ZeroMemory(&Dst, sizeof(Dst));
            }
        }
        if (UseMrt)
        {
            for (S = 1u; S < PS4GPU_MRT_MAX_TARGETS; ++S)
            {
                PS4OGL_HW_SURFACE_DESC Surface;
                PS4GPU_MRT_TARGET *Rtv = &MrtReq.Rtvs[S - 1u];

                if (!Ps4OglFboGetDrawSurfaceAt(Context->FboState, S, &Surface))
                    continue;
                if (Surface.BoHandle == 0u)
                    return FALSE;

                TargetWidth = TargetWidth != 0u ? min(TargetWidth, Surface.Width) : Surface.Width;
                TargetHeight = TargetHeight != 0u ? min(TargetHeight, Surface.Height) : Surface.Height;
                MrtReq.RtvBoHandles[S - 1u] = Surface.BoHandle;
                Rtv->Address = (ULONGLONG)Surface.BaseRow * Surface.PitchPixels * sizeof(ULONG);
                Rtv->Format = Ps4OglGetProgRtvFormat(&Surface, FALSE);
                Rtv->Width = Surface.Width;
                Rtv->Height = Surface.Height;
                Rtv->PitchBytes = Surface.PitchPixels * sizeof(ULONG);
                if ((Desc->PsColorExportMask & (1u << S)) != 0u)
                {
                    Rtv->ColorWriteMask = Ps4OglGetDrawBufferColorMask(S);
                    Rtv->BlendEnable = Ps4OglIsDrawBufferBlendEnabled(S) && Rtv->ColorWriteMask != 0u;
                    AnyExtraWrite |= Rtv->ColorWriteMask != 0u;
                    AnyExtraBlend |= Rtv->BlendEnable != 0u;
                }
            }
        }
        if (TargetWidth == 0u)
        {
            /* Depth-only FBO (e.g., shadow map with GL_NONE draw buffer) */
            if (!Ps4OglFboGetDrawDepthSurface(Context->FboState, &Dsv) || Dsv.BoHandle == 0u)
                return UseMrt && !CountOcclusion;
            TargetWidth = Dsv.Width;
            TargetHeight = Dsv.Height;
        }
        DrawFlags |= PS4_3D_DRAW_Y_UP;
        if (Context->MappedBatchActive)
            Ps4OglFlushHwBatch(Context, FALSE);
        Ps4OglFboFlushDrawPendingClear(Context->FboState);
    }
    else
    {
        if (!Ps4OglFboHost_GetDefaultDrawFb(Context, &Dst) || Dst.BoHandle == 0u)
            return FALSE;
        TargetWidth = Dst.Width;
        TargetHeight = Dst.Height;
        /* Flush any buffered fixed-function batch or deferred clear in exact order. */
        if (Context->HwVertCount > 0u || Context->MappedBatchActive || Context->PendingHwClear)
            Ps4OglFlushHwBatch(Context, FALSE);

        if (UseMrt && Context->CoreProfile && Ps4OglFboHasExtraDefaultDrawBuffers(Context->FboState))
        {
            for (S = 1u; S < PS4GPU_MRT_MAX_TARGETS; ++S)
            {
                PS4OGL_HW_SURFACE_DESC Surface;
                PS4GPU_MRT_TARGET *Rtv = &MrtReq.Rtvs[S - 1u];
                BOOL Main, FrontColor;
                ULONG Mask;

                if ((Desc->PsColorExportMask & (1u << S)) == 0u)
                    continue;
                Mask = Ps4OglGetDrawBufferColorMask(S);
                if (Mask == 0u)
                    continue;
                Ps4OglFboDefaultColorTargets(Context->FboState, S, &Main, &FrontColor);
                if (!Main && !FrontColor)
                    continue;
                if (!(FrontColor ? Ps4OglFboHost_GetFrontDrawFb : Ps4OglFboHost_GetDefaultFb)(Context, &Surface) ||
                    Surface.BoHandle == 0u || Surface.Width != Dst.Width || Surface.Height != Dst.Height)
                    return FALSE;

                MrtReq.RtvBoHandles[S - 1u] = Surface.BoHandle;
                Rtv->Address = (ULONGLONG)Surface.BaseRow * Surface.PitchPixels * sizeof(ULONG);
                Rtv->Format = Ps4OglGetProgRtvFormat(&Surface, FALSE);
                Rtv->Width = Surface.Width;
                Rtv->Height = Surface.Height;
                Rtv->PitchBytes = Surface.PitchPixels * sizeof(ULONG);
                Rtv->ColorWriteMask = Mask;
                AnyExtraWrite = TRUE;
                AnyExtraBlend |= Ps4OglIsDrawBufferBlendEnabled(S);
                ExtraDefaultFront |= FrontColor;
                ExtraDefaultBack |= Main;
            }
        }
    }

    VpX = 0.0f;
    VpY = 0.0f;
    VpW = (float)TargetWidth;
    VpH = (float)TargetHeight;

    if (Native != NULL)
    {
        HwColorMask = Ps4OglGetHwColorMask(Native);
        DepthTest = (Native->Depth.Test != GL_FALSE);
        DepthWrite = DepthTest && (Native->Depth.Mask != GL_FALSE);
        StencilOn = (Native->Stencil.Enabled != GL_FALSE);

        if (Native->Polygon.CullFlag)
        {
            if (Native->Polygon.CullFaceMode == GL_FRONT)
                CullMode = PS4_3D_CULL_FRONT;
            else if (Native->Polygon.CullFaceMode == GL_BACK)
                CullMode = PS4_3D_CULL_BACK;
            else if (Native->Polygon.CullFaceMode == GL_FRONT_AND_BACK &&
                     (Desc->Topology == PS4_3D_TOPO_TRILIST || Desc->Topology == PS4_3D_TOPO_TRISTRIP))
                return TRUE;
        }

        if (Native->Polygon.FrontFace == GL_CCW)
            DrawFlags |= PS4_3D_DRAW_FRONT_CCW;
        if (Native->Polygon.FrontMode == GL_LINE || Native->Polygon.BackMode == GL_LINE)
            DrawFlags |= PS4_3D_DRAW_WIREFRAME;

        if (Native->Scissor.Enabled)
        {
            LONGLONG X0 = Native->Scissor.X;
            LONGLONG Y0 = Native->Scissor.Y;
            LONGLONG X1 = X0 + Native->Scissor.Width;
            LONGLONG Y1 = Y0 + Native->Scissor.Height;

            if (X0 < 0) X0 = 0;
            if (Y0 < 0) Y0 = 0;
            if (X1 > (GLint)TargetWidth) X1 = (GLint)TargetWidth;
            if (Y1 > (GLint)TargetHeight) Y1 = (GLint)TargetHeight;
            if (X1 <= X0 || Y1 <= Y0)
                return TRUE;

            ScLeft = (LONG)X0;
            ScRight = (LONG)X1;
            if (Dst.IsDefaultFb)
            {
                ScTop = (LONG)Dst.Height - (LONG)Y1;
                ScBottom = (LONG)Dst.Height - (LONG)Y0;
            }
            else
            {
                ScTop = (LONG)Y0;
                ScBottom = (LONG)Y1;
            }
            DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
        }

        if (Native->Viewport.Width <= 0 || Native->Viewport.Height <= 0)
            return TRUE;

        VpX = (float)Native->Viewport.X;
        VpW = (float)Native->Viewport.Width;
        VpH = (float)Native->Viewport.Height;
        VpY = Dst.IsDefaultFb
            ? (float)((LONG)Dst.Height - (Native->Viewport.Y + Native->Viewport.Height))
            : (float)Native->Viewport.Y;
        VpMinZ = (float)Native->Viewport.Near;
        VpMaxZ = (float)Native->Viewport.Far;
    }
    else
    {
        DrawFlags |= PS4_3D_DRAW_FRONT_CCW;
    }

    if (UseMrt)
    {
        GLint DrawBuffer;
        if (Dst.BoHandle == 0u || (Desc->PsColorExportMask & 1u) == 0u ||
            (Dst.IsDefaultFb && Ps4OglFboHandleGetIntegerv(Context->FboState, GL_DRAW_BUFFER, &DrawBuffer) &&
             DrawBuffer == GL_NONE))
            HwColorMask = 0u;
    }
    if (Ps4OglFboDefaultColorWritesDisabled(Context->FboState))
        HwColorMask = 0u;
    if (Dst.InternalFormat == GL_RGB16F || Dst.InternalFormat == GL_RGB32F)
        HwColorMask &= 0x7u; /* The storage has an alpha channel that must stay one. */

    if (ExtraDefaultFront || ExtraDefaultBack)
    {
        if (FramebufferSrgb || AnyExtraBlend || (HwColorMask != 0u && BlendOn))
        {
            Ps4OglFboHost_SetError(Context, GL_INVALID_OPERATION, "default MRT requires unblended linear encoding");
            return TRUE;
        }
        BlendOn = FALSE;
    }

    if (Dst.IsDefaultFb && HwColorMask != 0u && BlendOn && Desc->PsBlendCodeOffset != 0u &&
        Ps4WddmNeedsPackedBlendExport(Ps4OglGetProgRtvFormat(&Dst, FramebufferSrgb)))
    {
        PackedBlend = TRUE;
        UseMrt = FALSE;
    }

    if (HwColorMask == 0u && !AnyExtraWrite && !DepthWrite && !StencilOn && !CountOcclusion)
        return TRUE;

    BroadcastColor = HwColorMask != 0u && Ps4OglFboDrawsFrontAndBack(Context->FboState);
    if (BroadcastColor && (!Ps4OglFboHost_GetFrontDrawFb(Context, &Front) ||
                          Front.Width != Dst.Width || Front.Height != Dst.Height ||
                          Front.BoHandle == Dst.BoHandle))
        return FALSE;

    NeedDsv = DepthTest || StencilOn || Desc->PsUsesDepthOut ||
              (CountOcclusion && Dst.BoHandle == 0u && !UseMrt);
    ZeroMemory(&Dsv, sizeof(Dsv));
    if (NeedDsv)
    {
        if (Dst.IsDefaultFb)
        {
            if (!Ps4OglEnsureDefaultDepthBo(Context, Dst.Width, Dst.Height, Dst.PitchPixels,
                                            Context->PendingHwDepthClear && Context->PendingHwStencilClear) ||
                !Ps4OglFlushDefaultDepthClear(Context))
            {
                if (Context->CoreProfile && Native != NULL)
                    Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "draw depth/stencil storage");
                return FALSE;
            }
            Dsv.BoHandle = Context->DefaultDepthBoHandle;
            Dsv.Width = Context->DefaultDepthBoWidth;
            Dsv.Height = Context->DefaultDepthBoHeight;
            Dsv.PitchPixels = Context->DefaultDepthBoPitchPixels;
            DsvFmt = (ULONG)PS4_3D_FMT_D24_UNORM_S8_UINT;
            HasDsv = TRUE;
        }
        else if (Context->FboState != NULL &&
                 Ps4OglFboGetDrawDepthSurface(Context->FboState, &Dsv) &&
                 Dsv.BoHandle != 0u)
        {
            DsvFmt = Ps4OglFboDepthFormatToPs43d(Dsv.InternalFormat);
            if (StencilOn && DsvFmt != (ULONG)PS4_3D_FMT_D24_UNORM_S8_UINT)
                DsvFmt = (ULONG)PS4_3D_FMT_D24_UNORM_S8_UINT;
            HasDsv = TRUE;
        }
    }

    if (HasDsv)
    {
        if (DepthTest)
            DrawFlags |= PS4_3D_DRAW_DEPTH_ENABLE;
        if (DepthWrite)
            DrawFlags |= PS4_3D_DRAW_DEPTH_WRITE;
        if (StencilOn)
            DrawFlags |= PS4_3D_DRAW_STENCIL_ENABLE;
    }
    if (Desc->PsUsesDepthOut && (HasDsv || UseMrt))
        DrawFlags |= PS4_3D_DRAW_PS_DEPTH_EXPORT;

    if (BlendOn)
        DrawFlags |= PS4_3D_DRAW_BLEND_ENABLE;
    if (Desc->PsUsesKill)
        DrawFlags |= PS4_3D_DRAW_PS_KILL_ENABLE;
    if (Desc->VsUsesInstancing)
        DrawFlags |= PS4_3D_DRAW_VS_INSTANCED;
    if (Desc->IndexData != NULL && Desc->IndexCount > 0u)
    {
        DrawFlags |= PS4_3D_DRAW_INDEXED;
        if (Desc->Index32Bit)
        {
            DrawFlags |= PS4_3D_DRAW_INDEX_32BIT;
            IndexBytes = Desc->IndexCount * 4u;
        }
        else
        {
            IndexBytes = Desc->IndexCount * 2u;
        }
    }

    /* Pack VB0, constants, indices and buffer textures into the fenced upload ring. */
    TotalUploadBytes = 0u;
    if (Desc->VertexData != NULL && Desc->VertexBytes > 0u)
    {
        VbRelOff = TotalUploadBytes;
        TotalUploadBytes = (TotalUploadBytes + Desc->VertexBytes + 63u) & ~63u;
    }
    Cb0UploadBytes = Desc->Cb0Bytes;
    if (Cb0UploadBytes == 0u && (((Desc->VsCbMask | Desc->PsCbMask) & 1u) != 0u))
        Cb0UploadBytes = 16u;
    if (Cb0UploadBytes > 0u)
    {
        Cb0UploadBytes = (Cb0UploadBytes + 15u) & ~15u;
        Cb0RelOff = TotalUploadBytes;
        TotalUploadBytes = (TotalUploadBytes + Cb0UploadBytes + 63u) & ~63u;
    }
    for (K = 0u; K < 3u; K++)
    {
        if (Desc->UboData[K] != NULL && Desc->UboBytes[K] > 0u)
        {
            ULONG Sz = (Desc->UboBytes[K] + 15u) & ~15u;
            UboRelOff[K] = TotalUploadBytes;
            TotalUploadBytes = (TotalUploadBytes + Sz + 63u) & ~63u;
        }
    }
    if (IndexBytes > 0u)
    {
        IbRelOff = TotalUploadBytes;
        TotalUploadBytes = (TotalUploadBytes + IndexBytes + 63u) & ~63u;
    }
    for (S = 0u; S < PS4_3D_MAX_PS_SRVS; ++S)
    {
        if (Context->FboState == NULL || (Desc->DrawSrvMask & (1u << S)) == 0u ||
            Desc->SamplerTarget[S] != GL_TEXTURE_BUFFER)
            continue;
        if (!Ps4OglFboGetBufferTexture(Context->FboState, Desc->SamplerTexUnit[S], &BufferTextures[S]))
            return FALSE;
        if (BufferTextures[S].Bytes != 0u)
        {
            BufferTexRelOff[S] = TotalUploadBytes;
            TotalUploadBytes = (TotalUploadBytes + BufferTextures[S].Bytes + 63u) & ~63u;
        }
    }

    if (TotalUploadBytes > 0u)
    {
        if (!Ps4OglEnsureVertexUploadBo(Context, TotalUploadBytes))
            return FALSE;
        if (!Ps4OglAllocVertexRingSpace(Context, TotalUploadBytes, 256u, &RingBase))
            return FALSE;

        if (Context->VertexUploadUserVa != NULL)
        {
            PUCHAR BasePtr = (PUCHAR)Context->VertexUploadUserVa + RingBase;

            if (Desc->VertexData != NULL && Desc->VertexBytes > 0u)
                CopyMemory(BasePtr + VbRelOff, Desc->VertexData, Desc->VertexBytes);
            if (Cb0UploadBytes > 0u)
            {
                if (Desc->Cb0Data != NULL && Desc->Cb0Bytes > 0u)
                {
                    CopyMemory(BasePtr + Cb0RelOff, Desc->Cb0Data, Desc->Cb0Bytes);
                    if (Cb0UploadBytes > Desc->Cb0Bytes)
                        ZeroMemory(BasePtr + Cb0RelOff + Desc->Cb0Bytes, Cb0UploadBytes - Desc->Cb0Bytes);
                }
                else
                {
                    ZeroMemory(BasePtr + Cb0RelOff, Cb0UploadBytes);
                }
                if (Desc->FragCoordParamsOffset != 0xFFFFFFFFu &&
                    Desc->FragCoordParamsOffset + 16u <= Cb0UploadBytes)
                {
                    float *Fc = (float *)(BasePtr + Cb0RelOff + Desc->FragCoordParamsOffset);
                    if (Dst.IsDefaultFb)
                    {
                        Fc[0] = -1.0f;
                        Fc[1] = (float)Dst.Height;
                    }
                    else
                    {
                        Fc[0] = 1.0f;
                        Fc[1] = 0.0f;
                    }
                    Fc[2] = 0.0f;
                    Fc[3] = 0.0f;
                }
            }
            for (K = 0u; K < 3u; K++)
            {
                if (Desc->UboData[K] != NULL && Desc->UboBytes[K] > 0u)
                    CopyMemory(BasePtr + UboRelOff[K], Desc->UboData[K], Desc->UboBytes[K]);
            }
            if (IndexBytes > 0u)
                CopyMemory(BasePtr + IbRelOff, Desc->IndexData, IndexBytes);
            for (S = 0u; S < PS4_3D_MAX_PS_SRVS; ++S)
            {
                if (BufferTextures[S].Bytes != 0u)
                    CopyMemory(BasePtr + BufferTexRelOff[S], BufferTextures[S].Data, BufferTextures[S].Bytes);
            }

            MemoryBarrier();
        }
        else
        {
            if (Desc->VertexData != NULL && Desc->VertexBytes > 0u)
            {
                if (!NT_SUCCESS(Ps4KmtBoWrite(Context->KmtDevice, Context->VertexUploadBoHandle,
                                              (ULONGLONG)(RingBase + VbRelOff),
                                              Desc->VertexData, Desc->VertexBytes)))
                    return FALSE;
            }
            if (Cb0UploadBytes > 0u)
            {
                UCHAR ZeroPad[16];
                ZeroMemory(ZeroPad, sizeof(ZeroPad));
                if (Desc->Cb0Data != NULL && Desc->Cb0Bytes > 0u)
                {
                    if (!NT_SUCCESS(Ps4KmtBoWrite(Context->KmtDevice, Context->VertexUploadBoHandle,
                                                  (ULONGLONG)(RingBase + Cb0RelOff),
                                                  Desc->Cb0Data, Desc->Cb0Bytes)))
                        return FALSE;
                }
                else
                {
                    if (!NT_SUCCESS(Ps4KmtBoWrite(Context->KmtDevice, Context->VertexUploadBoHandle,
                                                  (ULONGLONG)(RingBase + Cb0RelOff),
                                                  ZeroPad, 16u)))
                        return FALSE;
                }
                if (Desc->FragCoordParamsOffset != 0xFFFFFFFFu &&
                    Desc->FragCoordParamsOffset + 16u <= Cb0UploadBytes)
                {
                    float Fc[4];
                    Fc[0] = Dst.IsDefaultFb ? -1.0f : 1.0f;
                    Fc[1] = Dst.IsDefaultFb ? (float)Dst.Height : 0.0f;
                    Fc[2] = 0.0f;
                    Fc[3] = 0.0f;
                    if (!NT_SUCCESS(Ps4KmtBoWrite(Context->KmtDevice, Context->VertexUploadBoHandle,
                                                  (ULONGLONG)(RingBase + Cb0RelOff + Desc->FragCoordParamsOffset),
                                                  Fc, sizeof(Fc))))
                        return FALSE;
                }
            }
            for (K = 0u; K < 3u; K++)
            {
                if (Desc->UboData[K] != NULL && Desc->UboBytes[K] > 0u)
                {
                    if (!NT_SUCCESS(Ps4KmtBoWrite(Context->KmtDevice, Context->VertexUploadBoHandle,
                                                  (ULONGLONG)(RingBase + UboRelOff[K]),
                                                  Desc->UboData[K], Desc->UboBytes[K])))
                        return FALSE;
                }
            }
            if (IndexBytes > 0u)
            {
                if (!NT_SUCCESS(Ps4KmtBoWrite(Context->KmtDevice, Context->VertexUploadBoHandle,
                                              (ULONGLONG)(RingBase + IbRelOff),
                                              Desc->IndexData, IndexBytes)))
                    return FALSE;
            }
            for (S = 0u; S < PS4_3D_MAX_PS_SRVS; ++S)
            {
                if (BufferTextures[S].Bytes != 0u &&
                    !NT_SUCCESS(Ps4KmtBoWrite(Context->KmtDevice, Context->VertexUploadBoHandle,
                                              (ULONGLONG)(RingBase + BufferTexRelOff[S]),
                                              BufferTextures[S].Data, BufferTextures[S].Bytes)))
                    return FALSE;
            }
        }
    }

    ZeroMemory(&Req, sizeof(Req));
    Req.Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Req.Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Req.Cmd.Op = PS4_3D_OP_DRAW;
    Req.Cmd.Size = (ULONG)sizeof(PS4_WDDM_3D_CMD);

    if (Dst.BoHandle != 0u && (!(ExtraDefaultFront || ExtraDefaultBack) || HwColorMask != 0u))
    {
        ULONG Words;
        Ps4OglFboFloatFormat(Dst.InternalFormat, &Words);
        Req.RtvBoHandle = Dst.BoHandle;
        Req.Cmd.RtvAddress = (ULONGLONG)Dst.BaseRow * Dst.PitchPixels * Words * sizeof(ULONG);
        Req.Cmd.RtvFormat = Ps4OglGetProgRtvFormat(&Dst, FramebufferSrgb && !UseMrt);
        Req.Cmd.RtvWidth = Dst.Width;
        Req.Cmd.RtvHeight = Dst.Height;
        Req.Cmd.RtvPitchBytes = Dst.PitchPixels * Words * sizeof(ULONG);
    }

    if (HasDsv)
    {
        Req.DsvBoHandle = Dsv.BoHandle;
        Req.Cmd.DsvAddress = 0ULL;
        Req.Cmd.DsvFormat = DsvFmt;
        Req.Cmd.DsvWidth = Dsv.Width;
        Req.Cmd.DsvHeight = Dsv.Height;
        Req.Cmd.DsvPitchBytes = Dsv.PitchPixels * 4u;
    }

    Req.VsCodeBoHandle = Desc->ShaderBoHandle;
    Req.PsCodeBoHandle = Desc->ShaderBoHandle;
    Req.Cmd.Vs.CodeAddress = (ULONGLONG)Desc->VsCodeOffset;
    Req.Cmd.Vs.CodeSizeBytes = Desc->VsCodeBytes;
    Req.Cmd.Vs.PgmRsrc1 = Desc->VsPgmRsrc1;
    Req.Cmd.Vs.PgmRsrc2 = Desc->VsPgmRsrc2;
    Req.Cmd.Vs.ParamCount = Desc->ParamCount;

    Req.Cmd.Ps.CodeAddress = (ULONGLONG)Desc->PsCodeOffset;
    Req.Cmd.Ps.CodeSizeBytes = Desc->PsCodeBytes;
    Req.Cmd.Ps.PgmRsrc1 = Desc->PsPgmRsrc1;
    Req.Cmd.Ps.PgmRsrc2 = Desc->PsPgmRsrc2;
    if (PackedBlend)
    {
        Req.Cmd.Ps.CodeAddress = Desc->PsBlendCodeOffset;
        Req.Cmd.Ps.CodeSizeBytes = Desc->PsBlend->CodeBytes;
        Req.Cmd.Ps.PgmRsrc1 = Desc->PsBlend->PgmRsrc1;
        Req.Cmd.Ps.PgmRsrc2 = Desc->PsBlend->PgmRsrc2;
        Req.Cmd.Ps.Mrt0Export = PS4_3D_PS_EXPORT_FP16_ABGR;
    }
    Req.Cmd.Ps.ParamCount = Desc->ParamCount;
    Req.Cmd.Ps.PsInputEna = Desc->PsInputEna;
    for (K = 0u; K < PS4_3D_MAX_INTERP_PARAMS; K++)
        Req.Cmd.Ps.PsInputCntl[K] = Desc->PsInputCntl[K];

    if (Desc->VertexData != NULL && Desc->VertexBytes > 0u)
    {
        Req.VbBoHandle[0] = Context->VertexUploadBoHandle;
        Req.Cmd.Vbs[0].Address = (ULONGLONG)(RingBase + VbRelOff);
        Req.Cmd.Vbs[0].ByteSize = Desc->VertexBytes;
        Req.Cmd.Vbs[0].Stride = Desc->VertexStride;
    }

    if (Cb0UploadBytes > 0u)
    {
        if ((Desc->VsCbMask & 1u) != 0u)
        {
            Req.VsCbBoHandle[0] = Context->VertexUploadBoHandle;
            Req.Cmd.VsCbs[0].Address = (ULONGLONG)(RingBase + Cb0RelOff);
            Req.Cmd.VsCbs[0].ByteSize = Cb0UploadBytes;
        }
        if ((Desc->PsCbMask & 1u) != 0u)
        {
            Req.PsCbBoHandle[0] = Context->VertexUploadBoHandle;
            Req.Cmd.PsCbs[0].Address = (ULONGLONG)(RingBase + Cb0RelOff);
            Req.Cmd.PsCbs[0].ByteSize = Cb0UploadBytes;
        }
    }

    for (K = 0u; K < 3u; K++)
    {
        if (Desc->UboData[K] != NULL && Desc->UboBytes[K] > 0u)
        {
            ULONG Slot = K + 1u;
            ULONG Sz = (Desc->UboBytes[K] + 15u) & ~15u;
            if ((Desc->VsCbMask & (1u << Slot)) != 0u)
            {
                Req.VsCbBoHandle[Slot] = Context->VertexUploadBoHandle;
                Req.Cmd.VsCbs[Slot].Address = (ULONGLONG)(RingBase + UboRelOff[K]);
                Req.Cmd.VsCbs[Slot].ByteSize = Sz;
            }
            if ((Desc->PsCbMask & (1u << Slot)) != 0u)
            {
                Req.PsCbBoHandle[Slot] = Context->VertexUploadBoHandle;
                Req.Cmd.PsCbs[Slot].Address = (ULONGLONG)(RingBase + UboRelOff[K]);
                Req.Cmd.PsCbs[Slot].ByteSize = Sz;
            }
        }
    }

    if (IndexBytes > 0u)
    {
        Req.IbBoHandle = Context->VertexUploadBoHandle;
        Req.Cmd.IndexBufferAddress = (ULONGLONG)(RingBase + IbRelOff);
        Req.Cmd.IndexBufferByteSize = IndexBytes;
    }

    for (S = 0u; S < PS4_3D_MAX_PS_SRVS; S++)
    {
        PS4OGL_HW_SURFACE_DESC Tex;
        PS4OGL_HW_SAMPLER_DESC TexSamp;
        GLenum Target = Desc->SamplerTarget[S];
        BOOL SeamlessCube = Target == GL_TEXTURE_CUBE_MAP && (Context->Gl3CapMask & PS4OGL_CAP_SEAMLESS_CUBE) != 0u;
        BOOL CoreFlatTexture = Context->CoreProfile &&
            (Target == GL_TEXTURE_1D || Target == GL_TEXTURE_1D_ARRAY ||
             Target == GL_TEXTURE_2D || Target == GL_TEXTURE_RECTANGLE || Target == GL_TEXTURE_CUBE_MAP);

        if ((Desc->DrawSrvMask & (1u << S)) == 0u || Context->FboState == NULL)
            continue;

        if (Target == GL_TEXTURE_BUFFER)
        {
            if (BufferTextures[S].Bytes != 0u)
            {
                Req.PsSrvBoHandle[S] = Context->VertexUploadBoHandle;
                Req.Cmd.PsSrvs[S].Address = (ULONGLONG)(RingBase + BufferTexRelOff[S]);
                Req.Cmd.PsSrvs[S].Format = BufferTextures[S].Format;
                Req.Cmd.PsSrvs[S].Width = BufferTextures[S].Width;
                Req.Cmd.PsSrvs[S].ByteSize = BufferTextures[S].Bytes;
                Req.Cmd.PsSrvs[S].Flags = PS4_3D_SRV_FLAG_BUFFER | PS4_3D_SRV_FLAG_TYPED_BUFFER;
            }
            continue;
        }

        ZeroMemory(&Tex, sizeof(Tex));
        ZeroMemory(&TexSamp, sizeof(TexSamp));
        if (Ps4OglFboGetBoundTexture(Context->FboState, Desc->SamplerTexUnit[S], Target, &Tex, &TexSamp) ||
            CoreFlatTexture)
        {
            ULONG SampIndex = Desc->DrawSamplerIndex[S];
            ULONG Dim = PS4_3D_SRV_DIM_2D;
            ULONG Depth = 1u;
            ULONG Words, FloatFormat = Ps4OglFboFloatFormat(Tex.InternalFormat, &Words);
            BOOL Incomplete = FALSE;
            const PS4OGL_HW_SAMPLER_DESC *UseSamp =
                Desc->HasSamplerOverride[S] ? &Desc->SamplerOverride[S] : &TexSamp;

            if (Target == GL_TEXTURE_1D)
                Dim = PS4_3D_SRV_DIM_1D;
            else if (Target == GL_TEXTURE_CUBE_MAP)
                Dim = PS4_3D_SRV_DIM_CUBE;
            else if (Target == GL_TEXTURE_1D_ARRAY)
            {
                Dim = PS4_3D_SRV_DIM_1D_ARRAY;
                Depth = Tex.Depth;
            }
            else if (Target == GL_TEXTURE_3D || Target == GL_TEXTURE_2D_ARRAY)
            {
                Dim = (Target == GL_TEXTURE_3D) ? PS4_3D_SRV_DIM_3D : PS4_3D_SRV_DIM_2D_ARRAY;
                Depth = Tex.Depth;
            }

            Req.PsSrvBoHandle[S] = Tex.BoHandle;
            Req.Cmd.PsSrvs[S].Address = 0ULL;
            Req.Cmd.PsSrvs[S].Format = Tex.IsDepthStencil
                ? Ps4OglFboDepthFormatToPs43d(Tex.InternalFormat)
                : (ULONG)PS4_3D_FMT_B8G8R8A8_UNORM;
            if (Context->CoreProfile && Target == GL_TEXTURE_2D && Ps4OglFboIsSrgbFormat(Tex.InternalFormat))
                Req.Cmd.PsSrvs[S].Format = PS4_3D_FMT_B8G8R8A8_SRGB;
            if ((Context->CoreProfile || Dim != PS4_3D_SRV_DIM_2D) &&
                (Tex.InternalFormat == GL_RGB || Tex.InternalFormat == GL_RGB8))
                Req.Cmd.PsSrvs[S].Format = PS4_3D_FMT_B8G8R8X8_UNORM;
            if (FloatFormat != PS4_3D_FMT_UNKNOWN)
                Req.Cmd.PsSrvs[S].Format = FloatFormat;
            Req.Cmd.PsSrvs[S].Width = Tex.Width;
            Req.Cmd.PsSrvs[S].Height = Tex.Height;
            Req.Cmd.PsSrvs[S].PitchBytes = Tex.PitchPixels * Words * sizeof(ULONG);
            Req.Cmd.PsSrvs[S].ByteSize = Req.Cmd.PsSrvs[S].PitchBytes * Tex.Height * Depth;
            Req.Cmd.PsSrvs[S].Flags = PS4_3D_SRV_FLAG_SET_DIM(Dim);
            Req.Cmd.PsSrvs[S].DepthOrArray = Depth;
            Req.Cmd.PsSrvs[S].MipLevels = 1u;
            if (CoreFlatTexture && Target == GL_TEXTURE_2D && Tex.InternalFormat == GL_DEPTH_COMPONENT32F)
            {
                Req.Cmd.PsSrvs[S].Flags |= PS4_3D_SRV_FLAG_DEPTH_1D_TILED;
                Req.Cmd.PsSrvs[S].ByteSize = Req.Cmd.PsSrvs[S].PitchBytes * ((Tex.Height + 7u) & ~7u);
            }

            if (CoreFlatTexture)
            {
                GLenum Error = Ps4OglFboResolveFlatTexture(Context->FboState, Desc->SamplerTexUnit[S], Target, UseSamp,
                                                           (Context->GpuInfo.Caps & PS4GPU_CAP_GFX3D_NATIVE_MIP2D) != 0u,
                                                           &Req.Cmd.PsSrvs[S], &Req.PsSrvBoHandle[S], &Incomplete);
                if (Error != GL_NO_ERROR)
                {
                    Ps4OglFboHost_SetError(Context, Error, "draw flat texture");
                    return TRUE;
                }
                if (Target == GL_TEXTURE_CUBE_MAP && !SeamlessCube)
                {
                    /* A 2D array view restricts filtering to the face selected in the shader. */
                    Req.Cmd.PsSrvs[S].Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY);
                }
            }
            if (SampIndex != 0u)
            {
                PS4_3D_SAMPLER_DESC *Samp = &Req.Cmd.PsSamplers[SampIndex - 1u];
                Ps4OglFillPs43dSampler(UseSamp, Samp);
                if ((Req.Cmd.PsSrvs[S].Flags & PS4GPU_SRV_NATIVE_MIP2D) != 0u)
                {
                    float Last = (float)(Req.Cmd.PsSrvs[S].MipLevels - 1u);
                    Samp->MinLod = min(Samp->MinLod, Last);
                    Samp->MaxLod = min(Samp->MaxLod, Last);
                }
                else if (Incomplete)
                {
                    ZeroMemory(Samp, sizeof(*Samp));
                    Samp->AddressU = Samp->AddressV = Samp->AddressW = PS4_3D_ADDR_CLAMP;
                }
                else if (SeamlessCube)
                    Samp->AddressU = Samp->AddressV = PS4_3D_ADDR_BORDER;
            }
        }
    }

    Req.Cmd.DrawFlags = DrawFlags;
    Req.Cmd.Topology = Desc->Topology;
    Req.Cmd.VertexOrIndexCount = (IndexBytes > 0u) ? Desc->IndexCount : Desc->VertexCount;
    Req.Cmd.InstanceCount = (Desc->InstanceCount > 0u) ? Desc->InstanceCount : 1u;
    Req.Cmd.StartVertexOrIndex = (IndexBytes > 0u) ? 0u : Desc->StartVertex;
    Req.Cmd.BaseVertexLocation = (IndexBytes > 0u) ? Desc->BaseVertex : 0;
    Req.Cmd.StartInstanceLocation = Desc->StartInstance;

    Req.Cmd.ViewportX = VpX;
    Req.Cmd.ViewportY = VpY;
    Req.Cmd.ViewportWidth = VpW;
    Req.Cmd.ViewportHeight = VpH;
    Req.Cmd.ViewportMinDepth = VpMinZ;
    Req.Cmd.ViewportMaxDepth = VpMaxZ;
    Req.Cmd.ScissorLeft = ScLeft;
    Req.Cmd.ScissorTop = ScTop;
    Req.Cmd.ScissorRight = ScRight;
    Req.Cmd.ScissorBottom = ScBottom;

    Req.Cmd.CullMode = CullMode;
    Req.Cmd.ColorWriteMask = HwColorMask & 0x0Fu;

    if (BlendOn || AnyExtraBlend)
    {
        BOOL UseSeparate = Desc->HasGl3Blend &&
            (Native == NULL ||
             (Native->Color.BlendSrc == Desc->BlendSrcRgb &&
              Native->Color.BlendDst == Desc->BlendDstRgb));
        BOOL NativeConstantAlpha = (Context->GpuInfo.Caps & PS4GPU_CAP_GFX3D_CONSTANT_ALPHA) != 0u;
        BOOL Packed = TRUE;

        if (UseSeparate)
        {
            Req.Cmd.BlendOp = Ps4OglGlBlendOpToPs43d(Desc->BlendEqRgb);
            Req.Cmd.BlendOpAlpha = Ps4OglGlBlendOpToPs43d(Desc->BlendEqAlpha);
            Packed = Ps4OglPackProgBlendFactors(&Req.Cmd, Desc->BlendSrcRgb, Desc->BlendDstRgb,
                                               Desc->BlendSrcAlpha, Desc->BlendDstAlpha,
                                               Desc->BlendColor, NativeConstantAlpha);
        }
        else if (Native != NULL)
        {
            Req.Cmd.BlendOp = Desc->HasGl3Blend ? Ps4OglGlBlendOpToPs43d(Desc->BlendEqRgb) : PS4_3D_BLEND_OP_ADD;
            Req.Cmd.BlendOpAlpha = Desc->HasGl3Blend ? Ps4OglGlBlendOpToPs43d(Desc->BlendEqAlpha) : PS4_3D_BLEND_OP_ADD;
            Packed = Ps4OglPackProgBlendFactors(&Req.Cmd, Native->Color.BlendSrc, Native->Color.BlendDst,
                                               Native->Color.BlendSrc, Native->Color.BlendDst,
                                               Desc->HasGl3Blend ? Desc->BlendColor : NULL,
                                               NativeConstantAlpha);
        }
        if (!Packed)
        {
            Ps4OglFboHost_SetError(Context, GL_INVALID_OPERATION, "draw with distinct constant color and alpha");
            return TRUE;
        }
    }

    if (Native != NULL)
    {
        Req.Cmd.DepthFunc = Ps4OglGlCompareFuncToPs43d(Native->Depth.Func);
        Req.Cmd.StencilRef = (ULONG)(Native->Stencil.Ref & 0xFFu);
        Req.Cmd.StencilReadMask = (ULONG)(Native->Stencil.ValueMask & 0xFFu);
        Req.Cmd.StencilWriteMask = (ULONG)(Native->Stencil.WriteMask & 0xFFu);
        Req.Cmd.StencilFunc = Ps4OglGlCompareFuncToPs43d(Native->Stencil.Function);
        Req.Cmd.StencilFailOp = Ps4OglGlStencilOpToPs43d(Native->Stencil.FailFunc);
        Req.Cmd.StencilDepthFailOp = Ps4OglGlStencilOpToPs43d(Native->Stencil.ZFailFunc);
        Req.Cmd.StencilPassOp = Ps4OglGlStencilOpToPs43d(Native->Stencil.ZPassFunc);
    }
    else
    {
        Req.Cmd.DepthFunc = PS4_3D_CMP_LESS;
        Req.Cmd.StencilReadMask = 0xFFu;
        Req.Cmd.StencilWriteMask = 0xFFu;
        Req.Cmd.StencilFunc = PS4_3D_CMP_ALWAYS;
        Req.Cmd.StencilFailOp = PS4_3D_STENCIL_OP_KEEP;
        Req.Cmd.StencilDepthFailOp = PS4_3D_STENCIL_OP_KEEP;
        Req.Cmd.StencilPassOp = PS4_3D_STENCIL_OP_KEEP;
    }

    if (BroadcastColor)
    {
        /* Blend against each destination, but replay the original depth/stencil tests
         * on scratch storage so only the first draw updates shared depth/stencil. */
        Replay = Req;
        Replay.RtvBoHandle = Front.BoHandle;
        Replay.Cmd.RtvPitchBytes = Front.PitchPixels * sizeof(ULONG);
        if (HasDsv && (DepthWrite || StencilOn))
        {
            if (!Ps4OglSnapshotDefaultDepthForReplay(Context))
                return FALSE;
            Replay.DsvBoHandle = Context->DefaultDepthReplayBo.Handle;
        }
    }

    if (CountOcclusion)
        Ps4OglGl3PrepareOcclusionDraw(&Req);
    SubmitStarted = Ps4UmdStatsLockBegin();
    if (UseMrt)
    {
        MrtReq.Draw = Req;
        Status = Ps4KmtGfx3dProgMrt(Context->KmtDevice, &MrtReq);
        Req.Fence = MrtReq.Draw.Fence;
    }
    else
    {
        Status = Ps4KmtGfx3dProgDraw(Context->KmtDevice, &Req);
    }
    Ps4UmdStatsTimeEnd(PS4_UMD_STAT_SUBMIT_MICROSECONDS, SubmitStarted);
    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSHES, 1);
    if (!NT_SUCCESS(Status))
        return FALSE;
    if (Req.OcclusionBoHandle != 0u)
        Ps4OglGl3RecordOcclusionFence(Req.Fence);
    if (Req.Fence == 0ULL)
        return TRUE;

    if (BroadcastColor)
    {
        Ps4OglFboHost_MarkDefaultFbHwDirty(Context, FALSE, Req.Fence, PS4GPU_RING_GFX);
        if (UseMrt)
        {
            MrtReq.Draw = Replay;
            Status = Ps4KmtGfx3dProgMrt(Context->KmtDevice, &MrtReq);
            Replay.Fence = MrtReq.Draw.Fence;
        }
        else
            Status = Ps4KmtGfx3dProgDraw(Context->KmtDevice, &Replay);

        if (NT_SUCCESS(Status) && Replay.Fence != 0ULL)
            Ps4OglFboHost_MarkDefaultFbHwDirty(Context, TRUE, Replay.Fence, PS4GPU_RING_GFX);
        else
            Ps4OglFboHost_SetError(Context, GL_INVALID_OPERATION, "draw front color replay");
        Req.Fence = max(Req.Fence, Replay.Fence);
    }

    if (TotalUploadBytes > 0u)
    {
        Context->VertexUploadBoWriteOffset = RingBase + TotalUploadBytes;
        Ps4OglMarkVertexRingRangeFence(Context, RingBase, TotalUploadBytes, Req.Fence);
    }
    if (Req.Fence > Context->LastHwFence)
        Context->LastHwFence = Req.Fence;

    if (Dst.IsDefaultFb)
    {
        BOOL Slot0 = HwColorMask != 0u && !BroadcastColor;
        BOOL Slot0Front = Slot0 && Ps4OglFboDrawsFrontColor(Context->FboState);
        if (ExtraDefaultBack || (Slot0 && !Slot0Front))
            Ps4OglFboHost_MarkDefaultFbHwDirty(Context, FALSE, Req.Fence, PS4GPU_RING_GFX);
        if (ExtraDefaultFront || Slot0Front)
            Ps4OglFboHost_MarkDefaultFbHwDirty(Context, TRUE, Req.Fence, PS4GPU_RING_GFX);
    }
    else if (Context->FboState != NULL)
    {
        if (Dst.BoHandle != 0u)
            Ps4OglFboMarkDrawSurfaceDirty(Context->FboState, Req.Fence, PS4GPU_RING_GFX);
        if (UseMrt)
        {
            for (S = 1u; S < PS4GPU_MRT_MAX_TARGETS; ++S)
            {
                if (MrtReq.RtvBoHandles[S - 1u] != 0u)
                    Ps4OglFboMarkDrawSurfaceDirtyAt(Context->FboState, S, Req.Fence, PS4GPU_RING_GFX);
            }
        }
        if (HasDsv && (DepthWrite || StencilOn))
            Ps4OglFboMarkDrawDepthDirty(Context->FboState, Req.Fence, PS4GPU_RING_GFX);
    }

    if (Context->FboState != NULL)
    {
        for (S = 0u; S < PS4_3D_MAX_PS_SRVS; S++)
        {
            if (Req.PsSrvBoHandle[S] != 0u && Desc->SamplerTarget[S] != GL_TEXTURE_BUFFER)
                Ps4OglFboMarkTextureUsed(Context->FboState, Desc->SamplerTexUnit[S],
                                        Desc->SamplerTarget[S], Req.PsSrvBoHandle[S], Req.Fence, PS4GPU_RING_GFX);
        }
    }

    Context->HwDrawCalls++;
    if (Desc->Topology == PS4_3D_TOPO_TRILIST)
        Context->HwTriangles += (Req.Cmd.VertexOrIndexCount / 3u) * Req.Cmd.InstanceCount;
    else if (Desc->Topology == PS4_3D_TOPO_TRISTRIP && Req.Cmd.VertexOrIndexCount >= 3u)
        Context->HwTriangles += (Req.Cmd.VertexOrIndexCount - 2u) * Req.Cmd.InstanceCount;

    return TRUE;
}

LONGLONG
Ps4OglStatsDrawBegin(VOID)
{
    Ps4UmdStatsAdd(PS4_UMD_STAT_DRAWS, 1);
    return Ps4UmdStatsLockBegin();
}

VOID
Ps4OglStatsDrawEnd(
    _In_ LONGLONG Started)
{
    Ps4UmdStatsTimeEnd(PS4_UMD_STAT_DRAW_MICROSECONDS, Started);
}

BOOL
Ps4OglSubmitGl3ProgDraw(
    _In_ const PS4OGL_PROG_DRAW_DESC *Desc)
{
    PS4OGL_BUFFER_TEXTURE_VIEW BufferTextures[PS4_3D_MAX_PS_SRVS] = {{0}};
    BOOL Result = Ps4OglSubmitGl3ProgDrawInternal(Desc, BufferTextures);
    ULONG S;

    for (S = 0u; S < PS4_3D_MAX_PS_SRVS; ++S)
        Ps4OglGl3ReleaseTextureBuffer(BufferTextures[S].Buffer);
    return Result;
}

static VOID
Ps4OglDestroyBuiltinProg(
    _In_opt_ PPS4KMT_DEVICE KmtDevice,
    _Inout_ PPS4OGL_BUILTIN_PROG Prog)
{
    if (Prog == NULL)
        return;

    if (Prog->ShaderBoHandle != 0u && KmtDevice != NULL)
        Ps4KmtBoDestroy(KmtDevice, Prog->ShaderBoHandle);
    if (Prog->Ready)
        GlslGcnFreeProgram(&Prog->Gcn);
    ZeroMemory(Prog, sizeof(*Prog));
}

static VOID
Ps4OglDestroyAllBuiltinProgs(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    if (Context == NULL)
        return;
    Ps4OglDestroyBuiltinProg(Context->KmtDevice, &Context->BuiltinColorClip);
    Ps4OglDestroyBuiltinProg(Context->KmtDevice, &Context->BuiltinColorMvp);
    Ps4OglDestroyBuiltinProg(Context->KmtDevice, &Context->BuiltinTexMvp);
    Ps4OglDestroyBuiltinProg(Context->KmtDevice, &Context->BuiltinConvert);
}

static BOOL
Ps4OglEnsureBuiltinProg(
    _Inout_ PPS4OGL_CONTEXT Context,
    _Inout_ PPS4OGL_BUILTIN_PROG Prog,
    _In_ LPCSTR VsSource,
    _In_ LPCSTR FsSource,
    _In_ ULONG ExpectedAttribs,
    _In_ BOOL ExpectMvpUniform)
{
    GLSL_GCN_LINK_INPUT LinkIn;
    ULONG I;

    if (Prog->Ready)
        return TRUE;
    if (Prog->Tried)
        return FALSE;
    Prog->Tried = TRUE;

    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL)
        return FALSE;

    ZeroMemory(&LinkIn, sizeof(LinkIn));
    LinkIn.VsSource = VsSource;
    LinkIn.FsSource = FsSource;
    LinkIn.FragBuildBlendVariant = 1u;

    ZeroMemory(&Prog->Gcn, sizeof(Prog->Gcn));
    if (!GlslGcnLinkProgram(&LinkIn, &Prog->Gcn))
    {
        ZeroMemory(&Prog->Gcn, sizeof(Prog->Gcn));
        return FALSE;
    }

    if (Prog->Gcn.AttribCount != ExpectedAttribs ||
        Prog->Gcn.VertexStrideBytes != ExpectedAttribs * 16u ||
        Prog->Gcn.Vs.Code == NULL || Prog->Gcn.Vs.CodeBytes == 0u ||
        Prog->Gcn.Ps.Code == NULL || Prog->Gcn.Ps.CodeBytes == 0u)
    {
        GlslGcnFreeProgram(&Prog->Gcn);
        ZeroMemory(&Prog->Gcn, sizeof(Prog->Gcn));
        return FALSE;
    }

    for (I = 0u; I < ExpectedAttribs; I++)
    {
        if (Prog->Gcn.Attribs[I].Location != (int)I ||
            Prog->Gcn.Attribs[I].SlotIndex != I)
        {
            GlslGcnFreeProgram(&Prog->Gcn);
            ZeroMemory(&Prog->Gcn, sizeof(Prog->Gcn));
            return FALSE;
        }
    }

    Prog->MvpCbOffset = 0xFFFFFFFFu;
    if (ExpectMvpUniform)
    {
        for (I = 0u; I < Prog->Gcn.UniformCount; I++)
        {
            if (strcmp(Prog->Gcn.Uniforms[I].Name, "u_mvp") == 0 &&
                Prog->Gcn.Uniforms[I].CbOffset != 0xFFFFFFFFu &&
                Prog->Gcn.Uniforms[I].CbOffset + 64u <= Prog->Gcn.Cb0Bytes)
            {
                Prog->MvpCbOffset = Prog->Gcn.Uniforms[I].CbOffset;
                break;
            }
        }
        if (Prog->MvpCbOffset == 0xFFFFFFFFu)
        {
            GlslGcnFreeProgram(&Prog->Gcn);
            ZeroMemory(&Prog->Gcn, sizeof(Prog->Gcn));
            return FALSE;
        }
    }

    if (!Ps4OglCreateShaderBo(Prog->Gcn.Vs.Code,
                              Prog->Gcn.Vs.CodeBytes,
                              Prog->Gcn.Ps.Code,
                              Prog->Gcn.Ps.CodeBytes,
                              &Prog->Gcn.PsBlend,
                              &Prog->ShaderBoHandle,
                              &Prog->PsCodeOffset,
                              &Prog->PsBlendCodeOffset))
    {
        GlslGcnFreeProgram(&Prog->Gcn);
        ZeroMemory(&Prog->Gcn, sizeof(Prog->Gcn));
        return FALSE;
    }

    Prog->Ready = TRUE;
    return TRUE;
}

static VOID
Ps4OglFillBuiltinProgDesc(
    _In_ const PS4OGL_BUILTIN_PROG *Prog,
    _In_ ULONG Topology,
    _In_ const VOID *VertexData,
    _In_ ULONG VertexBytes,
    _In_ ULONG VertexStride,
    _In_ ULONG VertexCount,
    _In_opt_ const PS4OGL_GL3_BLEND_DESC *OptBlend,
    _Out_ PPS4OGL_PROG_DRAW_DESC Desc)
{
    ULONG I;

    ZeroMemory(Desc, sizeof(*Desc));
    Desc->ShaderBoHandle = Prog->ShaderBoHandle;
    Desc->VsCodeOffset = 0u;
    Desc->VsCodeBytes = Prog->Gcn.Vs.CodeBytes;
    Desc->VsPgmRsrc1 = Prog->Gcn.Vs.PgmRsrc1;
    Desc->VsPgmRsrc2 = Prog->Gcn.Vs.PgmRsrc2;
    Desc->PsCodeOffset = Prog->PsCodeOffset;
    Desc->PsBlend = &Prog->Gcn.PsBlend;
    Desc->PsBlendCodeOffset = Prog->PsBlendCodeOffset;
    Desc->PsCodeBytes = Prog->Gcn.Ps.CodeBytes;
    Desc->PsPgmRsrc1 = Prog->Gcn.Ps.PgmRsrc1;
    Desc->PsPgmRsrc2 = Prog->Gcn.Ps.PgmRsrc2;
    Desc->PsInputEna = Prog->Gcn.Ps.PsInputEna;
    Desc->ParamCount = Prog->Gcn.Ps.ParamCount;
    for (I = 0u; I < Prog->Gcn.Ps.ParamCount && I < PS4_3D_MAX_INTERP_PARAMS; I++)
        Desc->PsInputCntl[I] = Prog->Gcn.Ps.PsInputCntl[I];
    Desc->PsUsesKill = (Prog->Gcn.Ps.UsesKill != 0u);
    Desc->PsUsesDepthOut = (Prog->Gcn.Ps.UsesDepthOut != 0u);
    Desc->PsColorExportMask = Prog->Gcn.Ps.ColorExportMask;
    Desc->VsUsesInstancing = FALSE;

    Desc->Topology = Topology;
    Desc->VertexData = VertexData;
    Desc->VertexBytes = VertexBytes;
    Desc->VertexStride = VertexStride;
    Desc->VertexCount = VertexCount;
    Desc->InstanceCount = 1u;
    Desc->FragCoordParamsOffset = 0xFFFFFFFFu;
    Desc->VsCbMask = Prog->Gcn.Vs.UsedCbMask;
    Desc->PsCbMask = Prog->Gcn.Ps.UsedCbMask;

    if (OptBlend != NULL)
    {
        Desc->HasGl3Blend = TRUE;
        Desc->BlendEqRgb = OptBlend->BlendEqRgb;
        Desc->BlendEqAlpha = OptBlend->BlendEqAlpha;
        Desc->BlendSrcRgb = OptBlend->BlendSrcRgb;
        Desc->BlendDstRgb = OptBlend->BlendDstRgb;
        Desc->BlendSrcAlpha = OptBlend->BlendSrcAlpha;
        Desc->BlendDstAlpha = OptBlend->BlendDstAlpha;
        CopyMemory(Desc->BlendColor, OptBlend->BlendColor, sizeof(Desc->BlendColor));
    }
}

BOOL
Ps4OglSubmitBuiltinColorDraw(
    _In_ ULONG Topology,
    _In_opt_ const GLfloat *MvpMatrix,
    _In_reads_bytes_(VertexCount * 32u) const VOID *VertexData32,
    _In_ ULONG VertexCount,
    _In_opt_ const PS4OGL_GL3_BLEND_DESC *OptBlend)
{
    static const char kColorClipVs[] =
        "#version 330 core\n"
        "layout(location=0) in vec4 a_pos;\n"
        "layout(location=1) in vec4 a_col;\n"
        "out vec4 v_col;\n"
        "void main() { gl_Position = a_pos; v_col = a_col; }\n";
    static const char kColorMvpVs[] =
        "#version 330 core\n"
        "layout(location=0) in vec4 a_pos;\n"
        "layout(location=1) in vec4 a_col;\n"
        "uniform mat4 u_mvp;\n"
        "out vec4 v_col;\n"
        "void main() { gl_Position = u_mvp * a_pos; v_col = a_col; }\n";
    static const char kColorFs[] =
        "#version 330 core\n"
        "in vec4 v_col;\n"
        "out vec4 o_col;\n"
        "void main() { o_col = v_col; }\n";
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PPS4OGL_BUILTIN_PROG Prog;
    PS4OGL_PROG_DRAW_DESC Desc;
    UCHAR Cb0Buf[256];

    if (Context == NULL || !Context->HasHwGfx3d ||
        VertexData32 == NULL || VertexCount < 3u ||
        (ULONGLONG)VertexCount * 32ULL > (32ULL * 1024ULL * 1024ULL))
    {
        return FALSE;
    }

    if (MvpMatrix == NULL)
    {
        Prog = &Context->BuiltinColorClip;
        if (!Ps4OglEnsureBuiltinProg(Context, Prog, kColorClipVs, kColorFs, 2u, FALSE))
            return FALSE;
    }
    else
    {
        Prog = &Context->BuiltinColorMvp;
        if (!Ps4OglEnsureBuiltinProg(Context, Prog, kColorMvpVs, kColorFs, 2u, TRUE))
            return FALSE;
        if (Prog->Gcn.Cb0Bytes > sizeof(Cb0Buf))
            return FALSE;
    }

    Ps4OglFillBuiltinProgDesc(Prog,
                              Topology,
                              VertexData32,
                              VertexCount * 32u,
                              32u,
                              VertexCount,
                              OptBlend,
                              &Desc);
    if (MvpMatrix != NULL)
    {
        ZeroMemory(Cb0Buf, Prog->Gcn.Cb0Bytes);
        CopyMemory(Cb0Buf + Prog->MvpCbOffset, MvpMatrix, 64u);
        Desc.Cb0Data = Cb0Buf;
        Desc.Cb0Bytes = Prog->Gcn.Cb0Bytes;
    }
    return Ps4OglSubmitGl3ProgDraw(&Desc);
}

BOOL
Ps4OglSubmitBuiltinTexDraw(
    _In_ ULONG Topology,
    _In_opt_ const GLfloat *MvpMatrix,
    _In_ ULONG TextureUnit,
    _In_reads_bytes_(VertexCount * 48u) const VOID *VertexData48,
    _In_ ULONG VertexCount,
    _In_opt_ const PS4OGL_GL3_BLEND_DESC *OptBlend)
{
    static const char kTexMvpVs[] =
        "#version 330 core\n"
        "layout(location=0) in vec4 a_pos;\n"
        "layout(location=1) in vec4 a_col;\n"
        "layout(location=2) in vec4 a_uv;\n"
        "uniform mat4 u_mvp;\n"
        "out vec4 v_col;\n"
        "out vec2 v_uv;\n"
        "void main() { gl_Position = u_mvp * a_pos; v_col = a_col; v_uv = a_uv.xy; }\n";
    static const char kTexFs[] =
        "#version 330 core\n"
        "uniform sampler2D u_tex;\n"
        "in vec4 v_col;\n"
        "in vec2 v_uv;\n"
        "out vec4 o_col;\n"
        "void main() { o_col = texture(u_tex, v_uv) * v_col; }\n";
    static const GLfloat kIdentityMvp[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PPS4OGL_BUILTIN_PROG Prog;
    PS4OGL_PROG_DRAW_DESC Desc;
    PS4OGL_HW_SURFACE_DESC Tex;
    UCHAR Cb0Buf[256];

    if (Context == NULL || !Context->HasHwGfx3d || Context->FboState == NULL ||
        VertexData48 == NULL || VertexCount < 3u ||
        (ULONGLONG)VertexCount * 48ULL > (32ULL * 1024ULL * 1024ULL))
    {
        return FALSE;
    }

    ZeroMemory(&Tex, sizeof(Tex));
    if (!Ps4OglFboGetBoundTexture2D(Context->FboState, TextureUnit, &Tex) ||
        Tex.BoHandle == 0u)
    {
        return FALSE;
    }

    Prog = &Context->BuiltinTexMvp;
    if (!Ps4OglEnsureBuiltinProg(Context, Prog, kTexMvpVs, kTexFs, 3u, TRUE))
        return FALSE;
    if (Prog->Gcn.Cb0Bytes > sizeof(Cb0Buf))
        return FALSE;

    Ps4OglFillBuiltinProgDesc(Prog,
                              Topology,
                              VertexData48,
                              VertexCount * 48u,
                              48u,
                              VertexCount,
                              OptBlend,
                              &Desc);
    ZeroMemory(Cb0Buf, Prog->Gcn.Cb0Bytes);
    CopyMemory(Cb0Buf + Prog->MvpCbOffset,
               (MvpMatrix != NULL) ? MvpMatrix : kIdentityMvp,
               64u);
    Desc.Cb0Data = Cb0Buf;
    Desc.Cb0Bytes = Prog->Gcn.Cb0Bytes;
    Desc.DrawSrvMask = Prog->Gcn.Ps.UsedSrvMask & 1u;
    Desc.DrawSamplerIndex[0] = Prog->Gcn.DrawSamplerIndex[0];
    Desc.SamplerTexUnit[0] = TextureUnit;
    return Ps4OglSubmitGl3ProgDraw(&Desc);
}

static BOOL
Ps4OglEnsureConvertProg(_Inout_ PPS4OGL_CONTEXT Context)
{
    static const char kConvertVs[] =
        "#version 330 core\n"
        "layout(location=0) in vec4 a_pos;\n"
        "layout(location=1) in vec4 a_uv;\n"
        "layout(location=2) in vec4 a_keep;\n"
        "out vec2 v_uv;\n"
        "out vec4 v_keep;\n"
        "void main() { gl_Position = a_pos; v_uv = a_uv.xy; v_keep = a_keep; }\n";
    /* Select instead of multiplying: a discarded channel may be infinite. */
    static const char kConvertFs[] =
        "#version 330 core\n"
        "uniform sampler2D u_tex;\n"
        "in vec2 v_uv;\n"
        "in vec4 v_keep;\n"
        "out vec4 o_col;\n"
        "void main() {\n"
        "  vec4 c = texture(u_tex, v_uv);\n"
        "  o_col = vec4(v_keep.r > 0.5 ? c.r : 0.0, v_keep.g > 0.5 ? c.g : 0.0,\n"
        "               v_keep.b > 0.5 ? c.b : 0.0, v_keep.a > 0.5 ? c.a : 1.0);\n"
        "}\n";

    return Ps4OglEnsureBuiltinProg(Context, &Context->BuiltinConvert, kConvertVs, kConvertFs, 3u, FALSE) &&
           (Context->BuiltinConvert.Gcn.Ps.UsedSrvMask & 1u) != 0u &&
           Context->BuiltinConvert.Gcn.DrawSamplerIndex[0] != 0u;
}

/* The caller places the 192 bytes of vertices in VbBoHandle[0]. */
static VOID
Ps4OglBuildConvertQuad(
    _In_ const PS4OGL_BUILTIN_PROG *Prog,
    _In_ const PS4OGL_HW_SURFACE_DESC *Dst,
    _In_ const PS4OGL_HW_SURFACE_DESC *Src,
    _In_reads_(4) const ULONG *Rect,
    _In_ BOOL Linear,
    _Out_ PPS4GPU_ESCAPE_GFX3D_PROG_DRAW Req)
{
    PS4_WDDM_3D_CMD *Cmd = &Req->Cmd;
    PS4_3D_SAMPLER_DESC *Sampler = &Cmd->PsSamplers[Prog->Gcn.DrawSamplerIndex[0] - 1u];
    ULONG Words, Format, I;

    ZeroMemory(Req, sizeof(*Req));
    Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd->Op = PS4_3D_OP_DRAW;
    Cmd->Size = (ULONG)sizeof(*Cmd);

    /* OpenGL 3.3 blits neither decode nor encode sRGB, so BGRA8 always uses the UNORM format. */
    Format = Ps4OglFboFloatFormat(Dst->InternalFormat, &Words);
    Req->RtvBoHandle = Dst->BoHandle;
    Cmd->RtvFormat = Format != PS4_3D_FMT_UNKNOWN ? Format : PS4_3D_FMT_B8G8R8A8_UNORM;
    Cmd->RtvWidth = Dst->Width;
    Cmd->RtvHeight = Dst->Height;
    Cmd->RtvPitchBytes = Dst->PitchPixels * Words * sizeof(ULONG);
    Cmd->RtvAddress = (ULONGLONG)Dst->BaseRow * Cmd->RtvPitchBytes;
    Cmd->ColorWriteMask = 0xFu;

    Req->VsCodeBoHandle = Prog->ShaderBoHandle;
    Cmd->Vs.CodeSizeBytes = Prog->Gcn.Vs.CodeBytes;
    Cmd->Vs.PgmRsrc1 = Prog->Gcn.Vs.PgmRsrc1;
    Cmd->Vs.PgmRsrc2 = Prog->Gcn.Vs.PgmRsrc2;
    Cmd->Vs.ParamCount = Prog->Gcn.Ps.ParamCount;
    Req->PsCodeBoHandle = Prog->ShaderBoHandle;
    Cmd->Ps.CodeAddress = Prog->PsCodeOffset;
    Cmd->Ps.CodeSizeBytes = Prog->Gcn.Ps.CodeBytes;
    Cmd->Ps.PgmRsrc1 = Prog->Gcn.Ps.PgmRsrc1;
    Cmd->Ps.PgmRsrc2 = Prog->Gcn.Ps.PgmRsrc2;
    Cmd->Ps.PsInputEna = Prog->Gcn.Ps.PsInputEna;
    Cmd->Ps.ParamCount = Prog->Gcn.Ps.ParamCount;
    for (I = 0u; I < Prog->Gcn.Ps.ParamCount && I < PS4_3D_MAX_INTERP_PARAMS; ++I)
        Cmd->Ps.PsInputCntl[I] = Prog->Gcn.Ps.PsInputCntl[I];

    Format = Ps4OglFboFloatFormat(Src->InternalFormat, &Words);
    Req->PsSrvBoHandle[0] = Src->BoHandle;
    Cmd->PsSrvs[0].Format = Format != PS4_3D_FMT_UNKNOWN ? Format : PS4_3D_FMT_B8G8R8A8_UNORM;
    Cmd->PsSrvs[0].Width = Src->Width;
    Cmd->PsSrvs[0].Height = Src->Height;
    Cmd->PsSrvs[0].PitchBytes = Src->PitchPixels * Words * sizeof(ULONG);
    Cmd->PsSrvs[0].Address = (ULONGLONG)Src->BaseRow * Cmd->PsSrvs[0].PitchBytes;
    Cmd->PsSrvs[0].ByteSize = Cmd->PsSrvs[0].PitchBytes * Src->Height;
    Cmd->PsSrvs[0].Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D);
    Cmd->PsSrvs[0].DepthOrArray = 1u;
    Cmd->PsSrvs[0].MipLevels = 1u;
    Sampler->Flags = Linear ? PS4_3D_SAMP_FILTER_LINEAR_MIN | PS4_3D_SAMP_FILTER_LINEAR_MAG : 0u;
    Sampler->AddressU = Sampler->AddressV = Sampler->AddressW = PS4_3D_ADDR_CLAMP;

    Cmd->DrawFlags = PS4_3D_DRAW_GL_CLIP_Z | PS4_3D_DRAW_SCISSOR_ENABLE;
    Cmd->Topology = PS4_3D_TOPO_TRISTRIP;
    Cmd->VertexOrIndexCount = 4u;
    Cmd->InstanceCount = 1u;
    Cmd->CullMode = PS4_3D_CULL_NONE;
    Cmd->ViewportWidth = (float)Dst->Width;
    Cmd->ViewportHeight = (float)Dst->Height;
    Cmd->ViewportMaxDepth = 1.0f;
    Cmd->ScissorLeft = (LONG)Rect[0];
    Cmd->ScissorTop = (LONG)Rect[1];
    Cmd->ScissorRight = (LONG)Rect[2];
    Cmd->ScissorBottom = (LONG)Rect[3];
}

static BOOL
Ps4OglFboHost_SubmitConvertQuad(
    _In_opt_ PVOID Ctx,
    _In_ const PS4OGL_HW_SURFACE_DESC *Dst,
    _In_ const PS4OGL_HW_SURFACE_DESC *Src,
    _In_reads_(4) const GLfloat Verts[4][12],
    _In_reads_(4) const ULONG Rect[4],
    _In_ BOOL Linear,
    _Out_ PULONGLONG OutFence)
{
    PPS4OGL_CONTEXT Context = Ps4OglResolveHostContext(Ctx);
    PS4GPU_ESCAPE_GFX3D_PROG_DRAW Req;
    const ULONG Bytes = 4u * 12u * sizeof(GLfloat);
    ULONG Offset;

    *OutFence = 0ULL;
    if (Context == NULL || !Context->HasHwGfx3d || Context->KmtDevice == NULL ||
        !Ps4OglSatisfyQueuedSync(Context) || !Ps4OglEnsureConvertProg(Context))
        return FALSE;
    if (Context->HwVertCount > 0u || Context->MappedBatchActive || Context->PendingHwClear)
        Ps4OglFlushHwBatch(Context, FALSE);

    if (!Ps4OglEnsureVertexUploadBo(Context, Bytes) ||
        !Ps4OglAllocVertexRingSpace(Context, Bytes, 256u, &Offset))
        return FALSE;
    if (Context->VertexUploadUserVa != NULL)
    {
        CopyMemory((PUCHAR)Context->VertexUploadUserVa + Offset, Verts, Bytes);
        MemoryBarrier();
    }
    else if (!NT_SUCCESS(Ps4KmtBoWrite(Context->KmtDevice, Context->VertexUploadBoHandle, Offset, Verts, Bytes)))
        return FALSE;

    Ps4OglBuildConvertQuad(&Context->BuiltinConvert, Dst, Src, Rect, Linear, &Req);
    Req.VbBoHandle[0] = Context->VertexUploadBoHandle;
    Req.Cmd.Vbs[0].Address = Offset;
    Req.Cmd.Vbs[0].ByteSize = Bytes;
    Req.Cmd.Vbs[0].Stride = 12u * sizeof(GLfloat);
    if (!NT_SUCCESS(Ps4KmtGfx3dProgDraw(Context->KmtDevice, &Req)))
        return FALSE;

    Context->VertexUploadBoWriteOffset = Offset + Bytes;
    if (Req.Fence != 0ULL)
    {
        Ps4OglMarkVertexRingRangeFence(Context, Offset, Bytes, Req.Fence);
        Context->LastHwFence = max(Context->LastHwFence, Req.Fence);
    }
    Context->HwDrawCalls++;
    Context->HwTriangles += 2u;
    *OutFence = Req.Fence;
    return TRUE;
}

static VOID
Ps4OglMulMat4Vec4(
    _In_reads_(16) const GLfloat *M,
    _In_reads_(4) const GLfloat *V,
    _Out_writes_(4) GLfloat *Out)
{
    GLfloat X = M[0] * V[0] + M[4] * V[1] + M[8]  * V[2] + M[12] * V[3];
    GLfloat Y = M[1] * V[0] + M[5] * V[1] + M[9]  * V[2] + M[13] * V[3];
    GLfloat Z = M[2] * V[0] + M[6] * V[1] + M[10] * V[2] + M[14] * V[3];
    GLfloat W = M[3] * V[0] + M[7] * V[1] + M[11] * V[2] + M[15] * V[3];
    Out[0] = X;
    Out[1] = Y;
    Out[2] = Z;
    Out[3] = W;
}

static SIZE_T Ps4OglNativeGlTypeSize(GLenum Type);
static BOOL Ps4OglProjectImmediate(
    PPS4OGL_CONTEXT Context,
    const PS4GPU_VERTEX *Vertex,
    GLint *OutX,
    GLint *OutY,
    GLfloat *OutDepth);
static void Ps4OglWriteImmediatePixel(
    PPS4OGL_CONTEXT Context,
    GLint X,
    GLint Y,
    GLfloat Depth,
    const PS4GPU_VERTEX *Vertex);
static void Ps4OglRasterImmediateSegment(
    PPS4OGL_CONTEXT Context,
    const PS4GPU_VERTEX *A,
    const PS4GPU_VERTEX *B);

static VOID
Ps4OglMulMat4Mat4(
    _In_reads_(16) const GLfloat *A,
    _In_reads_(16) const GLfloat *B,
    _Out_writes_(16) GLfloat *Out)
{
    INT Col, Row;
    for (Col = 0; Col < 4; Col++)
    {
        for (Row = 0; Row < 4; Row++)
        {
            Out[Col * 4 + Row] =
                A[0 * 4 + Row] * B[Col * 4 + 0] +
                A[1 * 4 + Row] * B[Col * 4 + 1] +
                A[2 * 4 + Row] * B[Col * 4 + 2] +
                A[3 * 4 + Row] * B[Col * 4 + 3];
        }
    }
}

static BOOL
Ps4OglReadGl1Vertex(
    _In_ const PS4OGL_NATIVE_STATE *Native,
    _In_reads_(16) const GLfloat *Mvp,
    _In_ BOOL SkipMvp,
    _In_ ULONG Index,
    _Out_ PPS4GPU_VERTEX OutVert)
{
    const UCHAR *PosBase;
    SIZE_T PosMaxIndex;
    GLfloat Pos[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    GLfloat Clip[4];
    GLfloat TexCoord[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    GLfloat TexClip[4];
    GLfloat Col[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    INT C;

    if (Native->Array.Vertex.Size < 2 || Native->Array.Vertex.Size > 4 ||
        !Ps4OglGl3ResolveClientArray(&Native->Array.Vertex,
            (SIZE_T)Native->Array.Vertex.Size *
                Ps4OglNativeGlTypeSize(Native->Array.Vertex.Type),
            &PosBase, &PosMaxIndex) ||
        Index > PosMaxIndex)
        return FALSE;

    PosBase += (SIZE_T)Index * (SIZE_T)Native->Array.Vertex.StrideB;
    switch (Native->Array.Vertex.Type)
    {
        case GL_FLOAT:
            for (C = 0; C < Native->Array.Vertex.Size; C++)
                Pos[C] = ((const GLfloat *)PosBase)[C];
            break;
        case GL_DOUBLE:
            for (C = 0; C < Native->Array.Vertex.Size; C++)
                Pos[C] = (GLfloat)((const GLdouble *)PosBase)[C];
            break;
        case GL_INT:
            for (C = 0; C < Native->Array.Vertex.Size; C++)
                Pos[C] = (GLfloat)((const GLint *)PosBase)[C];
            break;
        case GL_SHORT:
            for (C = 0; C < Native->Array.Vertex.Size; C++)
                Pos[C] = (GLfloat)((const GLshort *)PosBase)[C];
            break;
        default:
            return FALSE;
    }

    if (SkipMvp)
    {
        Clip[0] = Pos[0];
        Clip[1] = Pos[1];
        Clip[2] = Pos[2];
        Clip[3] = Pos[3];
    }
    else
    {
        Ps4OglMulMat4Vec4(Mvp, Pos, Clip);
    }

    if (Native->Array.Color.Enabled &&
        (Native->Array.Color.Size == 3 || Native->Array.Color.Size == 4))
    {
        const UCHAR *ColBase;
        SIZE_T ColMaxIndex;
        if (!Ps4OglGl3ResolveClientArray(&Native->Array.Color,
                (SIZE_T)Native->Array.Color.Size *
                    Ps4OglNativeGlTypeSize(Native->Array.Color.Type),
                &ColBase, &ColMaxIndex) ||
            Index > ColMaxIndex)
        {
            return FALSE;
        }
        ColBase += (SIZE_T)Index * (SIZE_T)Native->Array.Color.StrideB;
        if (Native->Array.Color.Type == GL_FLOAT)
        {
            for (C = 0; C < Native->Array.Color.Size; C++)
                Col[C] = ((const GLfloat *)ColBase)[C];
        }
        else if (Native->Array.Color.Type == GL_UNSIGNED_BYTE)
        {
            for (C = 0; C < Native->Array.Color.Size; C++)
                Col[C] = (GLfloat)ColBase[C] / 255.0f;
        }
        else
        {
            return FALSE;
        }
    }
    else
    {
        Col[0] = (GLfloat)Native->Current.ByteColor[0] / 255.0f;
        Col[1] = (GLfloat)Native->Current.ByteColor[1] / 255.0f;
        Col[2] = (GLfloat)Native->Current.ByteColor[2] / 255.0f;
        Col[3] = (GLfloat)Native->Current.ByteColor[3] / 255.0f;
    }

    OutVert->X = Clip[0];
    OutVert->Y = Clip[1];
    OutVert->Z = Clip[2];
    OutVert->W = Clip[3];
    OutVert->R = Col[0];
    OutVert->G = Col[1];
    OutVert->B = Col[2];
    OutVert->A = Col[3];
    if (Native->Array.TexCoord.Enabled)
    {
        const UCHAR *TexBase;
        SIZE_T TexMaxIndex, TexBytes;
        TexBytes = (SIZE_T)Native->Array.TexCoord.Size *
                   Ps4OglNativeGlTypeSize(Native->Array.TexCoord.Type);
        if (!Ps4OglGl3ResolveClientArray(
                &Native->Array.TexCoord, TexBytes, &TexBase, &TexMaxIndex) ||
            Index > TexMaxIndex)
        {
            return FALSE;
        }
        TexBase += (SIZE_T)Index * (SIZE_T)Native->Array.TexCoord.StrideB;
        switch (Native->Array.TexCoord.Type)
        {
            case GL_FLOAT:
                for (C = 0; C < Native->Array.TexCoord.Size; C++)
                    TexCoord[C] = ((const GLfloat *)TexBase)[C];
                break;
            case GL_DOUBLE:
                for (C = 0; C < Native->Array.TexCoord.Size; C++)
                    TexCoord[C] = (GLfloat)((const GLdouble *)TexBase)[C];
                break;
            case GL_INT:
                for (C = 0; C < Native->Array.TexCoord.Size; C++)
                    TexCoord[C] = (GLfloat)((const GLint *)TexBase)[C];
                break;
            case GL_SHORT:
                for (C = 0; C < Native->Array.TexCoord.Size; C++)
                    TexCoord[C] = (GLfloat)((const GLshort *)TexBase)[C];
                break;
            default:
                return FALSE;
        }
    }
    else
    {
        CopyMemory(TexCoord, Native->Current.TexCoord, sizeof(TexCoord));
    }
    Ps4OglMulMat4Vec4(Native->TextureMatrix, TexCoord, TexClip);
    OutVert->U = TexClip[0] / (TexClip[3] != 0.0f ? TexClip[3] : 1.0f);
    OutVert->V = TexClip[1] / (TexClip[3] != 0.0f ? TexClip[3] : 1.0f);
    OutVert->Pad0 = 0;
    OutVert->Pad1 = 0;
    return TRUE;
}

static __inline VOID
Ps4OglFillFastGl1Vert(
    _Out_ PPS4GPU_VERTEX Dst,
    _In_ const UCHAR *PosPtr,
    _In_ INT PosSize,
    _In_opt_ const UCHAR *ColPtr,
    _In_ INT ColSize,
    _In_ float ConstR,
    _In_ float ConstG,
    _In_ float ConstB,
    _In_ float ConstA)
{
    const GLfloat *P = (const GLfloat *)PosPtr;
    Dst->X = P[0];
    Dst->Y = P[1];
    Dst->Z = P[2];
    Dst->W = (PosSize == 4) ? P[3] : 1.0f;
    if (ColPtr != NULL)
    {
        const GLfloat *C = (const GLfloat *)ColPtr;
        Dst->R = C[0];
        Dst->G = C[1];
        Dst->B = C[2];
        Dst->A = (ColSize == 4) ? C[3] : 1.0f;
    }
    else
    {
        Dst->R = ConstR;
        Dst->G = ConstG;
        Dst->B = ConstB;
        Dst->A = ConstA;
    }
    Dst->U = 0.0f;
    Dst->V = 0.0f;
    Dst->Pad0 = 0;
    Dst->Pad1 = 0;
}

static BOOL
Ps4OglTryGl1PrimitiveDraw(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ GLenum Mode,
    _In_ GLint First,
    _In_ GLsizei Count)
{
    const PS4OGL_NATIVE_STATE *Native = &Context->Native;
    PS4GPU_VERTEX FirstVertex, Vertex, Previous;
    GLfloat Mvp[16];
    ULONG I;

    if (!Ps4OglSatisfyQueuedSync(Context) || !Ps4OglRefreshDrawable(Context))
        return FALSE;
    Ps4OglMulMat4Mat4(Native->ProjectionMatrix, Native->ModelViewMatrix, Mvp);
    if (Native->Texture.Enabled && Native->Texture.Target != GL_TEXTURE_2D)
    {
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
        return TRUE;
    }

    if (Native->Texture.Enabled)
    {
        ULONG SubmitCount = (ULONG)Count + (Mode == GL_LINE_LOOP && Count > 1 ? 1u : 0u);
        ULONG SubmitTopology =
            Mode == GL_POINTS ? PS4_3D_TOPO_POINTLIST :
            Mode == GL_LINES ? PS4_3D_TOPO_LINELIST : PS4_3D_TOPO_LINESTRIP;
        PS4OGL_GL3_BLEND_DESC BlendDesc;
        BOOL Submitted;

        if (!Context->HasHwGfx3d)
        {
            Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
            return TRUE;
        }
        Ps4OglFlushHwBatch(Context, FALSE);
        if (!Ps4OglEnsureHwVertCapacity(Context, SubmitCount))
            return FALSE;
        for (I = 0u; I < (ULONG)Count; I++)
        {
            if (!Ps4OglReadGl1Vertex(Native, Mvp, FALSE, (ULONG)First + I,
                                     &Context->HwVerts[I]))
            {
                Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
                return TRUE;
            }
        }
        if (Mode == GL_LINE_LOOP && Count > 1)
            Context->HwVerts[SubmitCount - 1u] = Context->HwVerts[0];
        BlendDesc.BlendEqRgb = Native->Color.BlendEquationRgb;
        BlendDesc.BlendEqAlpha = Native->Color.BlendEquationAlpha;
        BlendDesc.BlendSrcRgb = Native->Color.BlendSrc;
        BlendDesc.BlendDstRgb = Native->Color.BlendDst;
        BlendDesc.BlendSrcAlpha = Native->Color.BlendSrcAlpha;
        BlendDesc.BlendDstAlpha = Native->Color.BlendDstAlpha;
        CopyMemory(BlendDesc.BlendColor, Native->Color.BlendColor,
                   sizeof(BlendDesc.BlendColor));
        Submitted = Ps4OglSubmitBuiltinTexDraw(
            SubmitTopology,
            NULL,
            Ps4OglFboGetActiveTextureUnit(Context->FboState),
            Context->HwVerts,
            SubmitCount,
            &BlendDesc);
        if (!Submitted)
            Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
        return TRUE;
    }

    Ps4OglSyncHwToBackBuffer(Context);
    switch (Mode)
    {
        case GL_POINTS:
            for (I = 0u; I < (ULONG)Count; I++)
            {
                GLint X, Y, Dx, Dy;
                GLfloat Depth;
                GLint Radius = max(0, (GLint)(Native->Polygon.PointSize * 0.5f));
                if (!Ps4OglReadGl1Vertex(Native, Mvp, FALSE, (ULONG)First + I, &Vertex))
                {
                    Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
                    return TRUE;
                }
                if (!Ps4OglProjectImmediate(Context, &Vertex, &X, &Y, &Depth))
                    continue;
                for (Dy = -Radius; Dy <= Radius; Dy++)
                    for (Dx = -Radius; Dx <= Radius; Dx++)
                        Ps4OglWriteImmediatePixel(Context, X + Dx, Y + Dy, Depth, &Vertex);
            }
            return TRUE;

        case GL_LINES:
            for (I = 0u; I + 1u < (ULONG)Count; I += 2u)
            {
                if (!Ps4OglReadGl1Vertex(Native, Mvp, FALSE, (ULONG)First + I, &Previous) ||
                    !Ps4OglReadGl1Vertex(Native, Mvp, FALSE, (ULONG)First + I + 1u, &Vertex))
                {
                    Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
                    return TRUE;
                }
                Ps4OglRasterImmediateSegment(Context, &Previous, &Vertex);
            }
            return TRUE;

        case GL_LINE_STRIP:
        case GL_LINE_LOOP:
            if (Count == 0)
                return TRUE;
            if (!Ps4OglReadGl1Vertex(Native, Mvp, FALSE, (ULONG)First, &FirstVertex))
            {
                Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
                return TRUE;
            }
            Previous = FirstVertex;
            for (I = 1u; I < (ULONG)Count; I++)
            {
                if (!Ps4OglReadGl1Vertex(Native, Mvp, FALSE, (ULONG)First + I, &Vertex))
                {
                    Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
                    return TRUE;
                }
                Ps4OglRasterImmediateSegment(Context, &Previous, &Vertex);
                Previous = Vertex;
            }
            if (Mode == GL_LINE_LOOP && Count > 1)
                Ps4OglRasterImmediateSegment(Context, &Previous, &FirstVertex);
            return TRUE;

        default:
            return FALSE;
    }
}

static BOOL
Ps4OglTryGl1DrawArraysHw(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ GLenum Mode,
    _In_ GLint First,
    _In_ GLsizei Count)
{
    PPS4OGL_NATIVE_STATE Native = &Context->Native;
    GLfloat Mvp[16];
    BOOL IsIdentity;
    BOOL GpuMvpActive = FALSE;
    BOOL SkipCpuMvp;
    ULONG DesiredFlags = 0;
    ULONG NeededVerts = 0;
    INT PosSize;
    GLenum PosType;
    SIZE_T PosStride;
    BOOL UseColorArr;
    INT ColSize = 0;
    GLenum ColType = 0;
    SIZE_T ColStride = 0;
    const UCHAR *ResolvedPosBase = NULL;
    const UCHAR *ResolvedColBase = NULL;
    SIZE_T PosMaxIndex = 0u, ColMaxIndex = 0u;
    float ConstR, ConstG, ConstB, ConstA;
    PPS4GPU_VERTEX OutBuf;
    ULONG OutVerts = 0;
    ULONG I;
    BOOL UseHw;
    BOOL Textured;
    PS4OGL_GL3_BLEND_DESC BlendDesc;

    if (Context == NULL)
        return FALSE;
    Native = &Context->Native;
    if (Native->InsideBeginEnd)
        return FALSE;
    if (!Ps4OglRefreshDrawable(Context))
        return FALSE;
    if (First < 0 || Count < 0)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glDrawArrays");
        return TRUE;
    }
    if (Mode != GL_POINTS && Mode != GL_LINES && Mode != GL_LINE_STRIP &&
        Mode != GL_LINE_LOOP && Mode != GL_TRIANGLES && Mode != GL_TRIANGLE_STRIP &&
        Mode != GL_TRIANGLE_FAN && Mode != GL_QUADS && Mode != GL_POLYGON)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_ENUM, "glDrawArrays");
        return TRUE;
    }
    if (Count == 0)
        return TRUE;
    if (Mode == GL_POINTS || Mode == GL_LINES ||
        Mode == GL_LINE_STRIP || Mode == GL_LINE_LOOP)
        return Ps4OglTryGl1PrimitiveDraw(Context, Mode, First, Count);
    if (Count < 3)
    {
        if (Mode == GL_TRIANGLES || Mode == GL_TRIANGLE_STRIP ||
            Mode == GL_TRIANGLE_FAN || Mode == GL_POLYGON)
            return TRUE;
        return FALSE;
    }
    if ((ULONGLONG)(ULONG)First + (ULONGLONG)(ULONG)Count > 0xFFFFFFFFULL)
        return FALSE;
    if (!Native->Array.Vertex.Enabled)
        return FALSE;
    if (Native->Texture.Enabled && Native->Texture.Target != GL_TEXTURE_2D)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glDrawArrays");
        return TRUE;
    }
    Textured = Native->Texture.Enabled != GL_FALSE;
    if (Textured && (Native->Light.Enabled || Native->Fog.Enabled))
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glDrawArrays");
        return TRUE;
    }
    UseHw = Textured
        ? Context->HasHwGfx3d
        : (Context->HasHwGfx3d &&
           Ps4OglGetHwDrawFlags(Native, FALSE, &DesiredFlags));
    if (Textured && !UseHw)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glDrawArrays");
        return TRUE;
    }

    PosSize = Native->Array.Vertex.Size;
    PosType = Native->Array.Vertex.Type;
    PosStride = (SIZE_T)Native->Array.Vertex.StrideB;
    if (PosSize < 2 || PosSize > 4 ||
        (PosType != GL_FLOAT && PosType != GL_DOUBLE &&
         PosType != GL_INT && PosType != GL_SHORT))
    {
        return FALSE;
    }
    if (!Ps4OglGl3ResolveClientArray(&Native->Array.Vertex,
            (SIZE_T)PosSize * Ps4OglNativeGlTypeSize(PosType),
            &ResolvedPosBase, &PosMaxIndex) ||
        (SIZE_T)First + (SIZE_T)Count - 1u > PosMaxIndex)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glDrawArrays");
        return TRUE;
    }

    UseColorArr = (Native->Array.Color.Enabled &&
                   (Native->Array.Color.Size == 3 || Native->Array.Color.Size == 4));
    if (UseColorArr)
    {
        ColSize = Native->Array.Color.Size;
        ColType = Native->Array.Color.Type;
        ColStride = (SIZE_T)Native->Array.Color.StrideB;
        if (ColType != GL_FLOAT && ColType != GL_UNSIGNED_BYTE)
            return FALSE;
        if (!Ps4OglGl3ResolveClientArray(&Native->Array.Color,
                (SIZE_T)ColSize * Ps4OglNativeGlTypeSize(ColType),
                &ResolvedColBase, &ColMaxIndex) ||
            (SIZE_T)First + (SIZE_T)Count - 1u > ColMaxIndex)
        {
            Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glDrawArrays");
            return TRUE;
        }
    }

    switch (Mode)
    {
        case GL_TRIANGLES:
            NeededVerts = ((ULONG)Count / 3u) * 3u;
            break;
        case GL_TRIANGLE_STRIP:
        case GL_TRIANGLE_FAN:
        case GL_POLYGON:
            if ((ULONG)Count - 2u > (0xFFFFFFFFu / 3u))
                return FALSE;
            NeededVerts = ((ULONG)Count - 2u) * 3u;
            break;
        case GL_QUADS:
            if ((ULONG)Count / 4u == 0 || (ULONG)Count / 4u > (0xFFFFFFFFu / 6u))
                return FALSE;
            NeededVerts = ((ULONG)Count / 4u) * 6u;
            break;
        default:
            return FALSE;
    }
    if (NeededVerts < 3u)
        return FALSE;

    Ps4OglMulMat4Mat4(Native->ProjectionMatrix, Native->ModelViewMatrix, Mvp);
    IsIdentity = Ps4OglIsIdentityMat4(Mvp);

    /* Zero-loop WDDM programmable fast path for tightly interleaved float4 pos + float4 col
     * (32-byte stride, e.g. GL1Test D3DTEST_CLIP_VERTEX). Submits directly via D3DKMTRender
     * without CPU vertex repacking or 48-byte PS4GPU_VERTEX expansion. */
    if (UseHw && !Textured &&
        (Mode == GL_TRIANGLES || Mode == GL_TRIANGLE_STRIP) &&
        PosType == GL_FLOAT && PosSize == 4 &&
        UseColorArr && ColType == GL_FLOAT && ColSize == 4 &&
        PosStride == 32u && ColStride == 32u)
    {
        const UCHAR *PosBase = ResolvedPosBase + (SIZE_T)(ULONG)First * PosStride;
        const UCHAR *ColBase = ResolvedColBase + (SIZE_T)(ULONG)First * ColStride;
        if (ColBase == PosBase + 16u)
        {
            ULONG BuiltinTopo = (Mode == GL_TRIANGLE_STRIP)
                ? PS4_3D_TOPO_TRISTRIP
                : PS4_3D_TOPO_TRILIST;
            ULONG BuiltinVerts = (Mode == GL_TRIANGLE_STRIP)
                ? (ULONG)Count
                : NeededVerts;
            if (Ps4OglSubmitBuiltinColorDraw(BuiltinTopo,
                                             IsIdentity ? NULL : Mvp,
                                             PosBase,
                                             BuiltinVerts,
                                             NULL))
            {
                return TRUE;
            }
        }
    }

    if (Textured)
    {
        Ps4OglFlushHwBatch(Context, FALSE);
        if (!Ps4OglEnsureHwVertCapacity(Context, NeededVerts))
            return FALSE;
        OutBuf = Context->HwVerts;
    }
    else
    {
        OutBuf = Ps4OglBeginHwDrawVertices(Context,
                                           NeededVerts,
                                           DesiredFlags,
                                           IsIdentity ? NULL : Mvp,
                                           UseHw,
                                           &GpuMvpActive);
        if (OutBuf == NULL)
            return FALSE;
    }

    SkipCpuMvp = (Textured || IsIdentity || GpuMvpActive);
    ConstR = (float)Native->Current.ByteColor[0] / 255.0f;
    ConstG = (float)Native->Current.ByteColor[1] / 255.0f;
    ConstB = (float)Native->Current.ByteColor[2] / 255.0f;
    ConstA = (float)Native->Current.ByteColor[3] / 255.0f;

    /* Tight zero-copy fast path for float3/float4 positions + float4/float3/constant color. */
    if (!Textured && SkipCpuMvp &&
        PosType == GL_FLOAT &&
        (PosSize == 4 || PosSize == 3) &&
        (!UseColorArr || ColType == GL_FLOAT))
    {
        const UCHAR *PosBase = ResolvedPosBase + (SIZE_T)(ULONG)First * PosStride;
        const UCHAR *ColBase = UseColorArr
            ? (ResolvedColBase + (SIZE_T)(ULONG)First * ColStride)
            : NULL;

        if (Mode == GL_TRIANGLES)
        {
            if (PosSize == 4 && ColBase != NULL && ColSize == 4)
            {
                const UCHAR *PosPtr = PosBase;
                const UCHAR *ColPtr = ColBase;
                for (I = 0; I < NeededVerts; I++)
                {
                    const GLfloat *P = (const GLfloat *)PosPtr;
                    const GLfloat *C = (const GLfloat *)ColPtr;
                    PPS4GPU_VERTEX Dst = &OutBuf[I];
                    Dst->X = P[0];
                    Dst->Y = P[1];
                    Dst->Z = P[2];
                    Dst->W = P[3];
                    Dst->R = C[0];
                    Dst->G = C[1];
                    Dst->B = C[2];
                    Dst->A = C[3];
                    Dst->U = 0.0f;
                    Dst->V = 0.0f;
                    Dst->Pad0 = 0;
                    Dst->Pad1 = 0;
                    PosPtr += PosStride;
                    ColPtr += ColStride;
                }
            }
            else
            {
                const UCHAR *PosPtr = PosBase;
                const UCHAR *ColPtr = ColBase;
                for (I = 0; I < NeededVerts; I++)
                {
                    Ps4OglFillFastGl1Vert(&OutBuf[I],
                                          PosPtr, PosSize,
                                          ColPtr, ColSize,
                                          ConstR, ConstG, ConstB, ConstA);
                    PosPtr += PosStride;
                    if (ColPtr != NULL)
                        ColPtr += ColStride;
                }
            }
            return Ps4OglCommitHwDrawVertices(Context, NeededVerts);
        }
        else if (Mode == GL_TRIANGLE_STRIP)
        {
            ULONG Tris = (ULONG)Count - 2u;
            for (I = 0; I < Tris; I++)
            {
                ULONG O0 = I;
                ULONG O1 = (I & 1u) ? (I + 2u) : (I + 1u);
                ULONG O2 = (I & 1u) ? (I + 1u) : (I + 2u);
                Ps4OglFillFastGl1Vert(&OutBuf[OutVerts + 0u],
                                      PosBase + (SIZE_T)O0 * PosStride, PosSize,
                                      ColBase ? (ColBase + (SIZE_T)O0 * ColStride) : NULL, ColSize,
                                      ConstR, ConstG, ConstB, ConstA);
                Ps4OglFillFastGl1Vert(&OutBuf[OutVerts + 1u],
                                      PosBase + (SIZE_T)O1 * PosStride, PosSize,
                                      ColBase ? (ColBase + (SIZE_T)O1 * ColStride) : NULL, ColSize,
                                      ConstR, ConstG, ConstB, ConstA);
                Ps4OglFillFastGl1Vert(&OutBuf[OutVerts + 2u],
                                      PosBase + (SIZE_T)O2 * PosStride, PosSize,
                                      ColBase ? (ColBase + (SIZE_T)O2 * ColStride) : NULL, ColSize,
                                      ConstR, ConstG, ConstB, ConstA);
                OutVerts += 3u;
            }
            if (Textured)
            {
                BlendDesc.BlendEqRgb = Native->Color.BlendEquationRgb;
                BlendDesc.BlendEqAlpha = Native->Color.BlendEquationAlpha;
                BlendDesc.BlendSrcRgb = Native->Color.BlendSrc;
                BlendDesc.BlendDstRgb = Native->Color.BlendDst;
                BlendDesc.BlendSrcAlpha = Native->Color.BlendSrcAlpha;
                BlendDesc.BlendDstAlpha = Native->Color.BlendDstAlpha;
                CopyMemory(BlendDesc.BlendColor, Native->Color.BlendColor,
                           sizeof(BlendDesc.BlendColor));
                BOOL Submitted = Ps4OglSubmitBuiltinTexDraw(
                    PS4_3D_TOPO_TRILIST,
                    IsIdentity ? NULL : Mvp,
                    Ps4OglFboGetActiveTextureUnit(Context->FboState),
                    OutBuf,
                    OutVerts,
                    &BlendDesc);
                if (!Submitted)
                    Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glDrawArrays");
                return TRUE;
            }
            return Ps4OglCommitHwDrawVertices(Context, OutVerts);
        }
    }

    if (Mode == GL_TRIANGLES)
    {
        for (I = 0; I < NeededVerts; I++)
        {
            if (!Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, (ULONG)First + I, &OutBuf[I]))
            {
                Ps4OglCommitHwDrawVertices(Context, 0);
                return FALSE;
            }
        }
        OutVerts = NeededVerts;
    }
    else if (Mode == GL_TRIANGLE_STRIP)
    {
        ULONG Tris = (ULONG)Count - 2u;
        for (I = 0; I < Tris; I++)
        {
            ULONG I0 = (ULONG)First + I;
            ULONG I1 = (ULONG)First + ((I & 1u) ? (I + 2u) : (I + 1u));
            ULONG I2 = (ULONG)First + ((I & 1u) ? (I + 1u) : (I + 2u));
            if (!Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, I0, &OutBuf[OutVerts + 0u]) ||
                !Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, I1, &OutBuf[OutVerts + 1u]) ||
                !Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, I2, &OutBuf[OutVerts + 2u]))
            {
                Ps4OglCommitHwDrawVertices(Context, 0);
                return FALSE;
            }
            OutVerts += 3u;
        }
    }
    else if (Mode == GL_TRIANGLE_FAN || Mode == GL_POLYGON)
    {
        ULONG Tris = (ULONG)Count - 2u;
        PS4GPU_VERTEX V0;
        if (!Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, (ULONG)First, &V0))
        {
            Ps4OglCommitHwDrawVertices(Context, 0);
            return FALSE;
        }
        for (I = 0; I < Tris; I++)
        {
            OutBuf[OutVerts + 0u] = V0;
            if (!Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, (ULONG)First + I + 1u, &OutBuf[OutVerts + 1u]) ||
                !Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, (ULONG)First + I + 2u, &OutBuf[OutVerts + 2u]))
            {
                Ps4OglCommitHwDrawVertices(Context, 0);
                return FALSE;
            }
            OutVerts += 3u;
        }
    }
    else if (Mode == GL_QUADS)
    {
        ULONG Quads = (ULONG)Count / 4u;
        for (I = 0; I < Quads; I++)
        {
            ULONG B = (ULONG)First + I * 4u;
            PS4GPU_VERTEX V0, V1, V2, V3;
            if (!Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, B + 0u, &V0) ||
                !Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, B + 1u, &V1) ||
                !Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, B + 2u, &V2) ||
                !Ps4OglReadGl1Vertex(Native, Mvp, SkipCpuMvp, B + 3u, &V3))
            {
                Ps4OglCommitHwDrawVertices(Context, 0);
                return FALSE;
            }
            OutBuf[OutVerts + 0u] = V0;
            OutBuf[OutVerts + 1u] = V1;
            OutBuf[OutVerts + 2u] = V2;
            OutBuf[OutVerts + 3u] = V0;
            OutBuf[OutVerts + 4u] = V2;
            OutBuf[OutVerts + 5u] = V3;
            OutVerts += 6u;
        }
    }
    else
    {
        Ps4OglCommitHwDrawVertices(Context, 0);
        return FALSE;
    }

    return Ps4OglCommitHwDrawVertices(Context, OutVerts);
}

static BOOL
Ps4OglReadLegacyIndex(
    const GLvoid *Indices,
    GLenum Type,
    ULONG Position,
    ULONG *Out)
{
    const UCHAR *Raw = (const UCHAR *)Indices;
    switch (Type)
    {
        case GL_UNSIGNED_BYTE:
            *Out = Raw[Position];
            return TRUE;
        case GL_UNSIGNED_SHORT:
            *Out = ((const USHORT *)Raw)[Position];
            return TRUE;
        case GL_UNSIGNED_INT:
            *Out = ((const UINT *)Raw)[Position];
            return TRUE;
        default:
            return FALSE;
    }
}

static BOOL
Ps4OglTryGl1DrawElementsNative(
    PPS4OGL_CONTEXT Context,
    GLenum Mode,
    GLsizei Count,
    GLenum Type,
    const GLvoid *Indices)
{
    PPS4OGL_NATIVE_STATE State = &Context->Native;
    GLfloat Mvp[16];
    ULONG OutCount, I, Index, Written = 0u;
    ULONG Flags = 0u;
    const UCHAR *ResolvedIndices;
    SIZE_T IndexBytes;
    BOOL UseHw;
    PPS4GPU_VERTEX Out;
    BOOL Textured = State->Texture.Enabled != GL_FALSE;
    PS4OGL_GL3_BLEND_DESC BlendDesc;

    if (State->Texture.Enabled && State->Texture.Target != GL_TEXTURE_2D)
    {
        Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glDrawElements");
        return TRUE;
    }

    if (Count == 0)
        return TRUE;
    if (Count < 0)
    {
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glDrawElements");
        return TRUE;
    }
    if (Type != GL_UNSIGNED_BYTE && Type != GL_UNSIGNED_SHORT && Type != GL_UNSIGNED_INT)
    {
        Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glDrawElements");
        return TRUE;
    }
    if (!Ps4OglGl3ResolveElementArray(Indices, Count, Type,
                                      &ResolvedIndices, &IndexBytes))
    {
        Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glDrawElements");
        return TRUE;
    }
    UNREFERENCED_PARAMETER(IndexBytes);
    switch (Mode)
    {
        case GL_TRIANGLES:
            OutCount = ((ULONG)Count / 3u) * 3u;
            break;
        case GL_TRIANGLE_STRIP:
        case GL_TRIANGLE_FAN:
        case GL_POLYGON:
            OutCount = Count >= 3 ? ((ULONG)Count - 2u) * 3u : 0u;
            break;
        case GL_QUADS:
            OutCount = ((ULONG)Count / 4u) * 6u;
            break;
        default:
            Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glDrawElements");
            return TRUE;
    }
    if (OutCount == 0u || !State->Array.Vertex.Enabled)
    {
        if (OutCount != 0u)
            Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glDrawElements");
        return TRUE;
    }
    if (!Ps4OglRefreshDrawable(Context))
        return FALSE;
    Ps4OglMulMat4Mat4(State->ProjectionMatrix, State->ModelViewMatrix, Mvp);
    UseHw = Textured
        ? Context->HasHwGfx3d
        : (Context->HasHwGfx3d && Ps4OglGetHwDrawFlags(State, FALSE, &Flags));
    if (Textured && !UseHw)
    {
        Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glDrawElements");
        return TRUE;
    }
    if (Textured)
    {
        Ps4OglFlushHwBatch(Context, FALSE);
        if (!Ps4OglEnsureHwVertCapacity(Context, OutCount))
            return FALSE;
        Out = Context->HwVerts;
    }
    else
    {
        Out = Ps4OglBeginHwDrawVertices(Context, OutCount, Flags, NULL, UseHw, NULL);
        if (Out == NULL)
            return FALSE;
    }

#define PS4OGL_EMIT_LEGACY_INDEX(Position)                                      \
    do {                                                                        \
        if (!Ps4OglReadLegacyIndex(ResolvedIndices, Type, (Position), &Index) ||\
            !Ps4OglReadGl1Vertex(State, Mvp, FALSE, Index, &Out[Written++]))    \
            goto Invalid;                                                       \
    } while (0)

    if (Mode == GL_TRIANGLES)
    {
        for (I = 0u; I + 2u < (ULONG)Count; I += 3u)
        {
            PS4OGL_EMIT_LEGACY_INDEX(I);
            PS4OGL_EMIT_LEGACY_INDEX(I + 1u);
            PS4OGL_EMIT_LEGACY_INDEX(I + 2u);
        }
    }
    else if (Mode == GL_TRIANGLE_STRIP)
    {
        for (I = 0u; I + 2u < (ULONG)Count; I++)
        {
            PS4OGL_EMIT_LEGACY_INDEX(I);
            PS4OGL_EMIT_LEGACY_INDEX(I + ((I & 1u) ? 2u : 1u));
            PS4OGL_EMIT_LEGACY_INDEX(I + ((I & 1u) ? 1u : 2u));
        }
    }
    else if (Mode == GL_TRIANGLE_FAN || Mode == GL_POLYGON)
    {
        for (I = 1u; I + 1u < (ULONG)Count; I++)
        {
            PS4OGL_EMIT_LEGACY_INDEX(0u);
            PS4OGL_EMIT_LEGACY_INDEX(I);
            PS4OGL_EMIT_LEGACY_INDEX(I + 1u);
        }
    }
    else
    {
        for (I = 0u; I + 3u < (ULONG)Count; I += 4u)
        {
            PS4OGL_EMIT_LEGACY_INDEX(I);
            PS4OGL_EMIT_LEGACY_INDEX(I + 1u);
            PS4OGL_EMIT_LEGACY_INDEX(I + 2u);
            PS4OGL_EMIT_LEGACY_INDEX(I);
            PS4OGL_EMIT_LEGACY_INDEX(I + 2u);
            PS4OGL_EMIT_LEGACY_INDEX(I + 3u);
        }
    }
#undef PS4OGL_EMIT_LEGACY_INDEX

    if (Textured)
    {
        BOOL Submitted;
        BlendDesc.BlendEqRgb = State->Color.BlendEquationRgb;
        BlendDesc.BlendEqAlpha = State->Color.BlendEquationAlpha;
        BlendDesc.BlendSrcRgb = State->Color.BlendSrc;
        BlendDesc.BlendDstRgb = State->Color.BlendDst;
        BlendDesc.BlendSrcAlpha = State->Color.BlendSrcAlpha;
        BlendDesc.BlendDstAlpha = State->Color.BlendDstAlpha;
        CopyMemory(BlendDesc.BlendColor, State->Color.BlendColor,
                   sizeof(BlendDesc.BlendColor));
        Submitted = Ps4OglSubmitBuiltinTexDraw(
            PS4_3D_TOPO_TRILIST,
            NULL,
            Ps4OglFboGetActiveTextureUnit(Context->FboState),
            Out,
            Written,
            &BlendDesc);
        if (!Submitted)
            Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glDrawElements");
        return TRUE;
    }
    return Ps4OglCommitHwDrawVertices(Context, Written);

Invalid:
#undef PS4OGL_EMIT_LEGACY_INDEX
    Ps4OglCommitHwDrawVertices(Context, 0);
    Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glDrawElements");
    return TRUE;
}

static const GLubyte *
Ps4OglNativeGetString(
    GLenum Name)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PPS4OGL_NATIVE_STATE Native = Context != NULL ? &Context->Native : NULL;

    if (Native != NULL && Native->InsideBeginEnd)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glGetString");
        return NULL;
    }

    switch (Name)
    {
        case GL_VENDOR:
            return (const GLubyte *)"Sony / AMD (LiberNT PS4)";
        case GL_RENDERER:
            if (Context != NULL && Context->KmtDevice != NULL)
            {
                if (Context->GpuInfo.PciDeviceId == PS4GPU_PCI_DEVICE_GLADIUS)
                    return (const GLubyte *)"AMD Gladius GFX7 (PS4 Pro GPU)";
                return (const GLubyte *)"AMD Liverpool GFX7 (PS4 GPU)";
            }
            return (const GLubyte *)"AMD Liverpool GFX7 (PS4 GPU)";
        case GL_VERSION:
            if (Context == NULL)
                return NULL;
            switch (Context->MajorVersion * 10 + Context->MinorVersion)
            {
                case 11: return (const GLubyte *)"1.1.0 LiberNT PS4-GFX7";
                case 12: return (const GLubyte *)"1.2.0 LiberNT PS4-GFX7";
                case 13: return (const GLubyte *)"1.3.0 LiberNT PS4-GFX7";
                case 14: return (const GLubyte *)"1.4.0 LiberNT PS4-GFX7";
                case 15: return (const GLubyte *)"1.5.0 LiberNT PS4-GFX7";
                case 20: return (const GLubyte *)"2.0.0 LiberNT PS4-GFX7";
                case 21: return (const GLubyte *)"2.1.0 LiberNT PS4-GFX7";
                case 30: return (const GLubyte *)"3.0.0 LiberNT PS4-GFX7";
                case 31: return (const GLubyte *)"3.1.0 LiberNT PS4-GFX7";
                case 32: return (const GLubyte *)"3.2.0 LiberNT PS4-GFX7";
                case 33: return (const GLubyte *)"3.3.0 LiberNT PS4-GFX7";
                default: break;
            }
            return NULL;
        case GL_SHADING_LANGUAGE_VERSION:
            if (Context == NULL)
                return NULL;
            switch (Context->MajorVersion * 10 + Context->MinorVersion)
            {
                case 11:
                case 12:
                case 13:
                case 14:
                case 15:
                case 20: return (const GLubyte *)"1.10 LiberNT PS4-GFX7";
                case 21: return (const GLubyte *)"1.20 LiberNT PS4-GFX7";
                case 30: return (const GLubyte *)"1.30 LiberNT PS4-GFX7";
                case 31: return (const GLubyte *)"1.40 LiberNT PS4-GFX7";
                case 32: return (const GLubyte *)"1.50 LiberNT PS4-GFX7";
                case 33: return (const GLubyte *)"3.30 LiberNT PS4-GFX7";
                default: return NULL;
            }
        case GL_EXTENSIONS:
            if (Context == NULL || !Context->CoreProfile)
                return (const GLubyte *)Ps4OglExtensionsString;
            Ps4OglNativeSetError(Native, GL_INVALID_ENUM, "glGetString");
            return NULL;
        default:
            Ps4OglNativeSetError(Native, GL_INVALID_ENUM, "glGetString");
            return NULL;
    }
}

static const GLubyte * APIENTRY
Ps4OglApiGetString(GLenum Name)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL)
        return NULL;
    return Ps4OglNativeGetString(Name);
}

static ULONG
Ps4OglGl3CapBit(
    _In_ GLenum Cap)
{
    switch (Cap)
    {
        case GL_FRAMEBUFFER_SRGB:           return PS4OGL_CAP_FRAMEBUFFER_SRGB;
        case GL_PRIMITIVE_RESTART:          return PS4OGL_CAP_PRIMITIVE_RESTART;
        case GL_DEPTH_CLAMP:                return PS4OGL_CAP_DEPTH_CLAMP;
        case GL_TEXTURE_CUBE_MAP_SEAMLESS:  return PS4OGL_CAP_SEAMLESS_CUBE;
        case GL_PROGRAM_POINT_SIZE:         return (1u << 4);
        case GL_MULTISAMPLE:                return (1u << 5);
        case GL_SAMPLE_ALPHA_TO_COVERAGE:   return (1u << 6);
        case GL_SAMPLE_COVERAGE:            return (1u << 7);
        case GL_RASTERIZER_DISCARD:         return PS4OGL_CAP_RASTERIZER_DISCARD;
        case GL_CLIP_DISTANCE6:             return (1u << 9);
        case GL_CLIP_DISTANCE7:             return (1u << 10);
        case GL_SAMPLE_MASK:                return PS4OGL_CAP_SAMPLE_MASK;
        default:                            return 0u;
    }
}

BOOL
Ps4OglIsFramebufferSrgbEnabled(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    return Context != NULL &&
           (Context->Gl3CapMask & PS4OGL_CAP_FRAMEBUFFER_SRGB) != 0u;
}

BOOL
Ps4OglIsSampleMaskEnabled(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    return Context != NULL && (Context->Gl3CapMask & PS4OGL_CAP_SAMPLE_MASK) != 0u;
}

BOOL
Ps4OglIsRasterizerDiscardEnabled(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    return Context != NULL &&
           (Context->Gl3CapMask & PS4OGL_CAP_RASTERIZER_DISCARD) != 0u;
}

BOOL
Ps4OglGetPrimitiveRestartIndex(_Out_ GLuint *Index)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    *Index = (Context != NULL) ? Context->PrimitiveRestartIndex : 0u;
    return Context != NULL &&
           (Context->Gl3CapMask & PS4OGL_CAP_PRIMITIVE_RESTART) != 0u;
}

VOID
Ps4OglSetPrimitiveRestartIndex(_In_ GLuint Index)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();

    if (Context != NULL)
        Context->PrimitiveRestartIndex = Index;
}

VOID
Ps4OglSetDrawBufferColorMask(GLuint Index, GLboolean Red, GLboolean Green, GLboolean Blue, GLboolean Alpha)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PPS4OGL_NATIVE_STATE Native = Context != NULL ? &Context->Native : NULL;

    if (Native == NULL || Index >= PS4OGL_FBO_MAX_COLOR_ATTACH)
        return;
    if (Native->InsideBeginEnd)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glColorMaski");
        return;
    }

    if (!Context->HasIndexedColorMasks)
    {
        FillMemory(Context->ExtraColorMasks, sizeof(Context->ExtraColorMasks),
                   (UCHAR)Ps4OglGetHwColorMask(Native));
        Context->HasIndexedColorMasks = TRUE;
    }

    if (Index == 0u)
        Native->Color.ColorMask =
            (Red ? 8u : 0u) | (Green ? 4u : 0u) | (Blue ? 2u : 0u) | (Alpha ? 1u : 0u);
    else
        Context->ExtraColorMasks[Index - 1u] =
            (Red ? 1u : 0u) | (Green ? 2u : 0u) | (Blue ? 4u : 0u) | (Alpha ? 8u : 0u);
}

static void APIENTRY
Ps4OglApiBlendFunc(GLenum Src, GLenum Dst)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL)
        return;
    if (Ps4OglGl3HandleBlendFunc(Context->Gl3State, Src, Dst))
        return;
    Context->Native.Color.BlendSrc = Context->Native.Color.BlendSrcAlpha = Src;
    Context->Native.Color.BlendDst = Context->Native.Color.BlendDstAlpha = Dst;
}

static void APIENTRY
Ps4OglApiColorMask(GLboolean Red, GLboolean Green, GLboolean Blue, GLboolean Alpha)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL)
        return;
    if (!Context->Native.InsideBeginEnd)
    {
        Context->Native.Color.ColorMask =
            (Red ? 8u : 0u) | (Green ? 4u : 0u) | (Blue ? 2u : 0u) | (Alpha ? 1u : 0u);
        Context->HasIndexedColorMasks = FALSE;
    }
    else
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glColorMask");
}

BOOL
Ps4OglIsDrawBufferBlendEnabled(GLuint Index)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL || Index >= PS4OGL_FBO_MAX_COLOR_ATTACH)
        return FALSE;
    if (Index != 0u && Context->HasIndexedBlendEnables)
        return (Context->ExtraBlendEnables & (1u << Index)) != 0u;
    return Context->Native.Color.BlendEnabled != GL_FALSE;
}

VOID
Ps4OglSetDrawBufferBlendEnable(GLuint Index, BOOL Enable)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PPS4OGL_NATIVE_STATE Native = Context != NULL ? &Context->Native : NULL;

    if (Native == NULL || Index >= PS4OGL_FBO_MAX_COLOR_ATTACH)
        return;
    if (Native->InsideBeginEnd)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION,
                              Enable ? "glEnablei" : "glDisablei");
        return;
    }

    if (!Context->HasIndexedBlendEnables)
    {
        Context->ExtraBlendEnables = Native->Color.BlendEnabled ? ~0u : 0u;
        Context->HasIndexedBlendEnables = TRUE;
    }

    if (Index == 0u)
    {
        Native->Color.BlendEnabled = Enable ? GL_TRUE : GL_FALSE;
    }
    else if (Enable)
        Context->ExtraBlendEnables |= 1u << Index;
    else
        Context->ExtraBlendEnables &= ~(1u << Index);
}

static void
Ps4OglApiSetEnable(GLenum Cap, BOOL Enable)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    ULONG Bit = Ps4OglGl3CapBit(Cap);
    if (Bit != 0u)
    {
        if (Context != NULL)
        {
            if (Enable)
                Context->Gl3CapMask |= Bit;
            else
                Context->Gl3CapMask &= ~Bit;
        }
        return;
    }
    if (Context == NULL)
        return;
    if (Context->Native.InsideBeginEnd)
    {
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION,
                             Enable ? "glEnable" : "glDisable");
        return;
    }
    switch (Cap)
    {
        case GL_ALPHA_TEST:
            Context->Native.Color.AlphaEnabled = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_BLEND:
            Context->Native.Color.BlendEnabled = Enable ? GL_TRUE : GL_FALSE;
            Context->HasIndexedBlendEnables = FALSE;
            break;
        case GL_COLOR_LOGIC_OP:
            Context->Native.Color.ColorLogicOpEnabled = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_INDEX_LOGIC_OP:
            Context->Native.Color.IndexLogicOpEnabled = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_CULL_FACE:
            Context->Native.Polygon.CullFlag = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_DEPTH_TEST:
            Context->Native.Depth.Test = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_DITHER:
            Context->Native.Color.DitherEnabled = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_FOG:
            Context->Native.Fog.Enabled = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_LIGHTING:
            Context->Native.Light.Enabled = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_SCISSOR_TEST:
            Context->Native.Scissor.Enabled = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_STENCIL_TEST:
            Context->Native.Stencil.Enabled = Enable ? GL_TRUE : GL_FALSE;
            break;
        case GL_TEXTURE_1D:
        case GL_TEXTURE_2D:
        case GL_TEXTURE_3D:
        case GL_TEXTURE_CUBE_MAP:
            if (Enable)
            {
                Context->Native.Texture.Enabled = GL_TRUE;
                Context->Native.Texture.Target = Cap;
            }
            else if (Context->Native.Texture.Target == Cap)
            {
                Context->Native.Texture.Enabled = GL_FALSE;
            }
            break;
        default:
            Ps4OglNativeSetError(&Context->Native, GL_INVALID_ENUM,
                                 Enable ? "glEnable" : "glDisable");
            break;
    }
}

static void APIENTRY
Ps4OglApiEnable(GLenum Cap)
{
    Ps4OglApiSetEnable(Cap, TRUE);
}

static void APIENTRY
Ps4OglApiDisable(GLenum Cap)
{
    Ps4OglApiSetEnable(Cap, FALSE);
}

static GLboolean APIENTRY
Ps4OglApiIsEnabled(GLenum Cap)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    ULONG Bit = Ps4OglGl3CapBit(Cap);
    if (Bit != 0u)
    {
        return (Context != NULL && (Context->Gl3CapMask & Bit) != 0u) ? GL_TRUE : GL_FALSE;
    }
    if (Context == NULL)
        return GL_FALSE;
    switch (Cap)
    {
        case GL_ALPHA_TEST: return Context->Native.Color.AlphaEnabled;
        case GL_BLEND: return Context->Native.Color.BlendEnabled;
        case GL_COLOR_LOGIC_OP: return Context->Native.Color.ColorLogicOpEnabled;
        case GL_INDEX_LOGIC_OP: return Context->Native.Color.IndexLogicOpEnabled;
        case GL_CULL_FACE: return Context->Native.Polygon.CullFlag;
        case GL_DEPTH_TEST: return Context->Native.Depth.Test;
        case GL_DITHER: return Context->Native.Color.DitherEnabled;
        case GL_FOG: return Context->Native.Fog.Enabled;
        case GL_LIGHTING: return Context->Native.Light.Enabled;
        case GL_SCISSOR_TEST: return Context->Native.Scissor.Enabled;
        case GL_STENCIL_TEST: return Context->Native.Stencil.Enabled;
        case GL_TEXTURE_1D:
        case GL_TEXTURE_2D:
        case GL_TEXTURE_3D:
        case GL_TEXTURE_CUBE_MAP:
            return Context->Native.Texture.Enabled &&
                   Context->Native.Texture.Target == Cap;
        default:
            Ps4OglNativeSetError(&Context->Native, GL_INVALID_ENUM, "glIsEnabled");
            return GL_FALSE;
    }
}

static void
Ps4OglClearDefaultColorNative(PPS4OGL_CONTEXT Context)
{
    PPS4OGL_NATIVE_STATE State = &Context->Native;
    ULONG WriteMask = Ps4OglGetColorWriteMask(State);
    GLint X0 = 0, Y0 = 0;
    GLint X1 = (GLint)Context->Width, Y1 = (GLint)Context->Height;

    if (WriteMask == 0u)
        return;
    if (State->Scissor.Enabled)
    {
        X0 = max(0, State->Scissor.X);
        Y0 = max(0, State->Scissor.Y);
        X1 = min((GLint)Context->Width, State->Scissor.X + State->Scissor.Width);
        Y1 = min((GLint)Context->Height, State->Scissor.Y + State->Scissor.Height);
    }
    if (X0 >= X1 || Y0 >= Y1)
        return;

    if (WriteMask == 0xFFFFFFFFu && X0 == 0 && Y0 == 0 &&
        (ULONG)X1 == Context->Width && (ULONG)Y1 == Context->Height &&
        Context->HasHwGfx3d)
    {
        Context->HwVertCount = 0;
        Context->HwBatchUseMvp = FALSE;
        Context->MappedBatchActive = FALSE;
        Context->MappedBatchCount = 0;
        Context->PendingHwClear = TRUE;
        Context->PendingClearArgb = Context->ClearColorArgb;
        Context->HwRenderedToBo = FALSE;
        Context->SwDirty = FALSE;
        return;
    }

    Ps4OglSyncHwToBackBuffer(Context);
    for (GLint Y = Y0; Y < Y1; Y++)
    {
        for (GLint X = X0; X < X1; X++)
        {
            ULONG *Pixel = &Context->BackBuffer[(SIZE_T)Y * Context->Width + X];
            *Pixel = (*Pixel & ~WriteMask) | (Context->ClearColorArgb & WriteMask);
        }
    }
    Context->SwDirty = TRUE;
}

static VOID
Ps4OglClearNativeDepth(
    _Inout_ PPS4OGL_CONTEXT Context)
{
    if (Context == NULL || !Context->Native.Depth.Mask ||
        !Ps4OglNativeEnsureDepthBuffer(
            &Context->Native, Context->Width, Context->Height))
    {
        return;
    }

    {
        GLuint ClearDepth =
            (GLuint)(Context->Native.Depth.Clear * (GLdouble)0xFFFFFFFFu);
        GLsizei X0 = 0, Y0 = 0;
        GLsizei X1 = (GLsizei)Context->Width, Y1 = (GLsizei)Context->Height;
        if (Context->Native.Scissor.Enabled)
        {
            LONGLONG ScissorX1 =
                (LONGLONG)Context->Native.Scissor.X + Context->Native.Scissor.Width;
            LONGLONG ScissorY1 =
                (LONGLONG)Context->Native.Scissor.Y + Context->Native.Scissor.Height;
            X0 = (GLsizei)max((LONGLONG)0, (LONGLONG)Context->Native.Scissor.X);
            Y0 = (GLsizei)max((LONGLONG)0, (LONGLONG)Context->Native.Scissor.Y);
            X1 = (GLsizei)min((LONGLONG)Context->Width, ScissorX1);
            Y1 = (GLsizei)min((LONGLONG)Context->Height, ScissorY1);
        }
        if (X0 < X1 && Y0 < Y1)
        {
            GLsizei Width = X1 - X0;
            for (GLsizei Y = Y0; Y < Y1; Y++)
            {
                GLuint *Row = Context->Native.Depth.Buffer +
                    (SIZE_T)Y * Context->Width + X0;
                for (GLsizei X = 0; X < Width; X++)
                    Row[X] = ClearDepth;
            }
        }
    }
}

static void APIENTRY
Ps4OglApiClear(GLbitfield Mask)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL || !Ps4OglSatisfyQueuedSync(Context))
        return;
    if (Context != NULL && !Context->Native.InsideBeginEnd)
    {
        GLbitfield ValidMask = GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT;
        if (!Context->CoreProfile)
            ValidMask |= GL_ACCUM_BUFFER_BIT;
        if ((Mask & ~ValidMask) != 0u)
        {
            Ps4OglNativeSetError(&Context->Native, GL_INVALID_VALUE, "glClear");
            return;
        }
        if ((Context->Gl3CapMask & PS4OGL_CAP_RASTERIZER_DISCARD) != 0u ||
            Ps4OglGl3SkipConditionalDraw(Context->Gl3Input))
        {
            if (Ps4OglFboCheckFramebufferStatus(Context->FboState, GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                Ps4OglNativeSetError(&Context->Native, GL_INVALID_FRAMEBUFFER_OPERATION, "glClear");
            return;
        }
        if (Context->FboState != NULL &&
            Ps4OglFboHandleClear(Context->FboState, Mask))
        {
            return;
        }
        Ps4OglRefreshDrawableForHdc(Context, NULL);
        if ((Mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) != 0u)
        {
            Ps4OglHandleDefaultDepthClear(
                Context,
                (Mask & GL_DEPTH_BUFFER_BIT) != 0u,
                (Mask & GL_STENCIL_BUFFER_BIT) != 0u,
                (GLfloat)Context->Native.Depth.Clear,
                (GLuint)(Context->Native.Stencil.Clear & 0xFFu));
        }
        if ((Mask & GL_COLOR_BUFFER_BIT) != 0u &&
            (Mask & ~(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) == 0u)
        {
            if (Ps4OglFboDrawsFrontColor(Context->FboState) || Ps4OglFboDrawsFrontAndBack(Context->FboState) ||
                Ps4OglFboHasExtraDefaultDrawBuffers(Context->FboState))
            {
                Ps4OglFboClearDefaultColor(Context->FboState, Context->ClearColorArgb,
                                          Context->Native.Color.ClearColor, "glClear");
                Mask &= ~GL_COLOR_BUFFER_BIT;
            }
            else if (Ps4OglFboDefaultColorWritesDisabled(Context->FboState))
                Mask &= ~GL_COLOR_BUFFER_BIT;
        }
        if ((Mask & GL_COLOR_BUFFER_BIT) != 0u)
        {
            Ps4OglClearDefaultColorNative(Context);
            Mask &= ~GL_COLOR_BUFFER_BIT;
        }
    }
    else if (Context != NULL)
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glClear");

    if (Context != NULL && (Mask & GL_DEPTH_BUFFER_BIT) != 0u)
        Ps4OglClearNativeDepth(Context);
}

static void APIENTRY
Ps4OglApiFinish(void)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL || !Ps4OglSatisfyQueuedSync(Context))
        return;
    if (Context != NULL &&
        !Context->Native.InsideBeginEnd)
    {
        Ps4OglFlushHwForSync(TRUE);
        Ps4OglMaybePresentFrontBuffer(Context, TRUE);
    }
}

static void APIENTRY
Ps4OglApiFlush(void)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context != NULL &&
        !Context->Native.InsideBeginEnd)
    {
        if (Context->FboState != NULL)
            Ps4OglFboFlushDrawPendingClear(Context->FboState);
        Ps4OglFlushHwBatch(Context, FALSE);
        Ps4OglMaybePresentFrontBuffer(Context, FALSE);
    }
}

static void
Ps4OglStorePackDatum(UCHAR *Dest, ULONG Bytes, BOOL Swap, ULONG Value)
{
    ULONG I;

    for (I = 0; I < Bytes; I++)
        Dest[Swap ? Bytes - 1u - I : I] = (UCHAR)(Value >> (8u * I));
}

GLenum
Ps4OglDepthStencilScalarType(GLenum Type, ULONG *Bytes)
{
    switch (Type)
    {
        case GL_BYTE: case GL_UNSIGNED_BYTE:
            *Bytes = 1u;
            return GL_NO_ERROR;
        case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT:
            *Bytes = 2u;
            return GL_NO_ERROR;
        case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT:
            *Bytes = 4u;
            return GL_NO_ERROR;
        case GL_UNSIGNED_BYTE_3_3_2: case GL_UNSIGNED_BYTE_2_3_3_REV:
        case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_5_6_5_REV:
        case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_4_4_4_4_REV:
        case GL_UNSIGNED_SHORT_5_5_5_1: case GL_UNSIGNED_SHORT_1_5_5_5_REV:
        case GL_UNSIGNED_INT_8_8_8_8: case GL_UNSIGNED_INT_8_8_8_8_REV:
        case GL_UNSIGNED_INT_10_10_10_2: case GL_UNSIGNED_INT_2_10_10_10_REV:
        case GL_UNSIGNED_INT_10F_11F_11F_REV: case GL_UNSIGNED_INT_5_9_9_9_REV:
        case GL_UNSIGNED_INT_24_8: case GL_FLOAT_32_UNSIGNED_INT_24_8_REV:
            return GL_INVALID_OPERATION;
        default:
            return GL_INVALID_ENUM;
    }
}

void
Ps4OglPackDepthStencilSample(
    UCHAR *Dest, ULONG Bytes, GLenum Format, GLenum Type, BOOL Swap, GLfloat Depth, UCHAR Stencil)
{
    ULONG Value;

    if (Format == GL_STENCIL_INDEX)
    {
        Value = Stencil;
        if (Type == GL_BYTE)
            Value &= 0x7Fu;
        else if (Type == GL_FLOAT)
        {
            GLfloat Index = (GLfloat)Stencil;
            CopyMemory(&Value, &Index, sizeof(Value));
        }
        else if (Type == GL_HALF_FLOAT)
            Value = Ps4FboFloatToHalf((GLfloat)Stencil);
    }
    else
    {
        Depth = (Depth >= 0.0f) ? min(Depth, 1.0f) : 0.0f;
        switch (Type)
        {
            case GL_BYTE:           Value = (ULONG)(127.0 * Depth + 0.5); break;
            case GL_UNSIGNED_BYTE:  Value = (ULONG)(255.0 * Depth + 0.5); break;
            case GL_SHORT:          Value = (ULONG)(32767.0 * Depth + 0.5); break;
            case GL_UNSIGNED_SHORT: Value = (ULONG)(65535.0 * Depth + 0.5); break;
            case GL_INT:            Value = (ULONG)(2147483647.0 * Depth + 0.5); break;
            case GL_UNSIGNED_INT:   Value = (ULONG)(4294967295.0 * Depth + 0.5); break;
            case GL_HALF_FLOAT:     Value = Ps4FboFloatToHalf(Depth); break;
            case GL_UNSIGNED_INT_24_8:
                Value = ((ULONG)(16777215.0 * Depth + 0.5) << 8) | Stencil;
                break;
            case GL_FLOAT_32_UNSIGNED_INT_24_8_REV:
                /* The float is the only multi-byte component; stencil is an 8-bit index. */
                CopyMemory(&Value, &Depth, sizeof(Value));
                Ps4OglStorePackDatum(Dest, 4, Swap, Value);
                Ps4OglStorePackDatum(Dest + 4, 4, FALSE, Stencil);
                return;
            default:
                CopyMemory(&Value, &Depth, sizeof(Value));
                break;
        }
    }
    Ps4OglStorePackDatum(Dest, Bytes, Swap, Value);
}

static BOOL
Ps4OglReadHwDepthStencil(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ GLint X,
    _In_ GLint Y,
    _In_ GLsizei Width,
    _In_ GLsizei Height,
    _In_ GLenum Format,
    _In_ GLenum Type,
    _In_ GLvoid *Pixels)
{
    PPS4OGL_NATIVE_STATE Native = &Context->Native;
    const SIZE_T MaxSize = (SIZE_T)-1;
    SIZE_T RowBytes, LastRow, LastRowBytes;
    ULONG Bytes, X0, X1, Y0, Y1, TileX, BandSamples, BandY, Row;
    ULONGLONG StencilPlane;
    UCHAR *Tiles, *StencilTiles;
    GLfloat *DepthTiles;
    UCHAR *Dest;
    BOOL NamedFbo = Ps4OglFboGetReadBinding(Context->FboState) != 0u;
    BOOL NeedDepth = Format != GL_STENCIL_INDEX;
    BOOL NeedStencil = Format != GL_DEPTH_COMPONENT;
    BOOL Packed = NeedDepth && NeedStencil;
    PS4OGL_HW_SURFACE_DESC Surface;
    PS4OGL_SYNC_POINT Point = {0};
    BOOL ReadOk = TRUE;

    if (!NamedFbo && (Context->KmtDevice == NULL || !Context->HasHwGfx3d))
        return FALSE;
    if (Native->InsideBeginEnd)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels(depth)");
        return TRUE;
    }
    if (Width < 0 || Height < 0)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glReadPixels(depth)");
        return TRUE;
    }
    if (Packed)
    {
        if (Type == GL_UNSIGNED_INT_24_8)
            Bytes = 4;
        else if (Type == GL_FLOAT_32_UNSIGNED_INT_24_8_REV)
            Bytes = 8;
        else
        {
            Ps4OglNativeSetError(Native, GL_INVALID_ENUM, "glReadPixels(depth/stencil type)");
            return TRUE;
        }
    }
    else
    {
        GLenum Error = Ps4OglDepthStencilScalarType(Type, &Bytes);
        if (Error != GL_NO_ERROR)
        {
            Ps4OglNativeSetError(Native, Error, "glReadPixels(depth type)");
            return TRUE;
        }
    }
    if (NamedFbo)
    {
        GLenum Error = Ps4OglFboGetReadDepthStencilSurface(Context->FboState, Format, &Surface);
        if (Error != GL_NO_ERROR)
        {
            Ps4OglNativeSetError(Native, Error, "glReadPixels(depth/stencil attachment)");
            return TRUE;
        }
    }
    else
    {
        if (Width == 0 || Height == 0)
            return TRUE;
        if (!Ps4OglFboHost_GetDefaultDepthStencil(Context, &Surface))
        {
            Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels(depth/stencil storage)");
            return TRUE;
        }
    }

    if (Width == 0 || Height == 0)
        return TRUE;

    RowBytes = (SIZE_T)(Native->Pack.RowLength > 0 ? Native->Pack.RowLength : Width) * Bytes;
    RowBytes = (RowBytes + (SIZE_T)Native->Pack.Alignment - 1u) &
               ~((SIZE_T)Native->Pack.Alignment - 1u);
    LastRow = (SIZE_T)Native->Pack.SkipRows + (SIZE_T)Height - 1u;
    LastRowBytes = ((SIZE_T)Native->Pack.SkipPixels + (SIZE_T)Width) * Bytes;
    if (LastRow > (MaxSize - LastRowBytes) / RowBytes)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels(depth pack size)");
        return TRUE;
    }

    Dest = Pixels;
    if (Ps4OglGl3IsPboBound(Context->Gl3Input, FALSE))
    {
        SIZE_T Offset = (SIZE_T)(UINT_PTR)Pixels;
        Dest = (Offset % Bytes == 0) ?
            Ps4OglGl3GetPboPtr(Context->Gl3Input, FALSE, Offset, LastRow * RowBytes + LastRowBytes) : NULL;
        if (Dest == NULL)
        {
            Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels(depth pack buffer)");
            return TRUE;
        }
    }
    if (Dest == NULL)
        return TRUE;

    if ((LONGLONG)X + Width <= 0 || (LONGLONG)Y + Height <= 0)
        return TRUE;
    X0 = (ULONG)max(X, 0);
    X1 = (ULONG)min((LONGLONG)X + Width, Surface.Width);
    Y0 = (ULONG)max(Y, 0);
    Y1 = (ULONG)min((LONGLONG)Y + Height, Surface.Height);
    if (X0 >= X1 || Y0 >= Y1)
        return TRUE;

    if (Surface.LastFenceRing == PS4GPU_RING_SDMA0)
        Point.SdmaFence = Surface.LastFence;
    else
        Point.GfxFence = Surface.LastFence;
    if (Ps4OglWaitSyncPoint(&Point, 2000000000ULL) != GL_CONDITION_SATISFIED)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels(depth fence)");
        return TRUE;
    }

    TileX = X0 / 8u;
    BandSamples = ((X1 - 1u) / 8u - TileX + 1u) * 64u;
    Tiles = HeapAlloc(GetProcessHeap(), 0, BandSamples *
                      ((NeedDepth ? sizeof(GLfloat) : 0u) + (NeedStencil ? 1u : 0u)));
    if (Tiles == NULL)
    {
        Ps4OglNativeSetError(Native, GL_OUT_OF_MEMORY, "glReadPixels(depth tiles)");
        return TRUE;
    }
    DepthTiles = NeedDepth ? (GLfloat *)Tiles : NULL;
    StencilTiles = NeedStencil ? Tiles + (NeedDepth ? BandSamples * sizeof(GLfloat) : 0u) : NULL;
    StencilPlane = Ps4OglStencilPlaneOffset(Surface.PitchPixels, Surface.Height);
    BandY = ~(ULONG)0;
    for (Row = Y0; Row < Y1; Row++)
    {
        ULONG MemY = Surface.IsDefaultFb ? Surface.Height - 1u - Row : Row;
        ULONG Col;
        UCHAR *Out = Dest + ((SIZE_T)Native->Pack.SkipRows + (SIZE_T)((LONGLONG)Row - Y)) * RowBytes +
                     ((SIZE_T)Native->Pack.SkipPixels + (SIZE_T)((LONGLONG)X0 - X)) * Bytes;

        if (BandY != MemY / 8u)
        {
            ULONGLONG Offset;
            BandY = MemY / 8u;
            Offset = ((ULONGLONG)BandY * (Surface.PitchPixels / 8u) + TileX) * 64u;
            if ((DepthTiles != NULL &&
                 Ps4KmtBoRead(Context->KmtDevice, Surface.BoHandle, Offset * sizeof(GLfloat),
                              DepthTiles, BandSamples * sizeof(GLfloat)) != STATUS_SUCCESS) ||
                (StencilTiles != NULL &&
                 Ps4KmtBoRead(Context->KmtDevice, Surface.BoHandle, StencilPlane + Offset,
                              StencilTiles, BandSamples) != STATUS_SUCCESS))
            {
                ReadOk = FALSE;
                break;
            }
        }

        for (Col = X0; Col < X1; Col++, Out += Bytes)
        {
            ULONG Index = (Col / 8u - TileX) * 64u + Ps4OglFboDepthMicrotileIndex(Col, MemY);
            Ps4OglPackDepthStencilSample(Out, Bytes, Format, Type, Native->Pack.SwapBytes,
                                         DepthTiles != NULL ? DepthTiles[Index] : 0.0f,
                                         StencilTiles != NULL ? StencilTiles[Index] : 0u);
        }
    }
    HeapFree(GetProcessHeap(), 0, Tiles);
    if (!ReadOk)
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels(depth transfer)");
    return TRUE;
}

static BOOL
Ps4OglReadDefaultPixelsNative(
    _Inout_ PPS4OGL_CONTEXT Context,
    _In_ GLint X,
    _In_ GLint Y,
    _In_ GLsizei Width,
    _In_ GLsizei Height,
    _In_ GLenum Format,
    _In_ GLenum Type,
    _Out_opt_ GLvoid *Pixels)
{
    PPS4OGL_NATIVE_STATE Native = &Context->Native;
    ULONG Components;
    ULONG ComponentBytes = 0u;
    ULONG BytesPerPixel = 0u;
    SIZE_T RowBytes, LastRow;
    UCHAR *Dest = (UCHAR *)Pixels;

    if (Context == NULL || Native->InsideBeginEnd)
    {
        if (Context != NULL)
            Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels");
        return FALSE;
    }
    if (Width < 0 || Height < 0)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glReadPixels");
        return TRUE;
    }
    switch (Format)
    {
        case GL_ALPHA: Components = 1u; break;
        case GL_LUMINANCE:
        case GL_RED:
        case GL_STENCIL_INDEX:
        case GL_DEPTH_COMPONENT: Components = 1u; break;
        case GL_RGB:
        case GL_BGR: Components = 3u; break;
        case GL_RGBA:
        case GL_BGRA: Components = 4u; break;
        case GL_DEPTH_STENCIL:
            Components = 2u;
            break;
        default:
            Ps4OglNativeSetError(Native, GL_INVALID_ENUM, "glReadPixels");
            return TRUE;
    }
    switch (Type)
    {
        case GL_UNSIGNED_BYTE:
            ComponentBytes = 1u;
            break;
        case GL_FLOAT:
            ComponentBytes = 4u;
            break;
        case GL_UNSIGNED_INT_24_8:
            if (Format != GL_DEPTH_STENCIL)
            {
                Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels");
                return TRUE;
            }
            Components = 1u;
            ComponentBytes = 4u;
            break;
        default:
            Ps4OglNativeSetError(Native, GL_INVALID_ENUM, "glReadPixels");
            return TRUE;
    }
    BytesPerPixel = Components * ComponentBytes;
    if (BytesPerPixel == 0u)
        return TRUE;

    RowBytes = (SIZE_T)(Native->Pack.RowLength > 0 ? Native->Pack.RowLength : Width) *
               BytesPerPixel;
    RowBytes = (RowBytes + (SIZE_T)Native->Pack.Alignment - 1u) &
               ~((SIZE_T)Native->Pack.Alignment - 1u);
    LastRow = (SIZE_T)Native->Pack.SkipRows + (SIZE_T)Height;

    if (Ps4OglGl3IsPboBound(Context->Gl3Input, FALSE))
    {
        SIZE_T Offset = (SIZE_T)(UINT_PTR)Pixels;
        SIZE_T Needed = LastRow * RowBytes +
                        (SIZE_T)Native->Pack.SkipPixels * BytesPerPixel +
                        (SIZE_T)Width * BytesPerPixel;
        Dest = Ps4OglGl3GetPboPtr(Context->Gl3Input, FALSE, Offset, Needed);
        if (Dest == NULL)
            Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels");
    }
    else if (Dest == NULL)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glReadPixels");
    }
    if (Dest == NULL || Width == 0 || Height == 0)
        return TRUE;

    for (GLint Row = 0; Row < Height; Row++)
    {
        UCHAR *Out = Dest + ((SIZE_T)Native->Pack.SkipRows + (SIZE_T)Row) * RowBytes +
                     (SIZE_T)Native->Pack.SkipPixels * BytesPerPixel;
        GLint Py = Y + Row;
        for (GLint Col = 0; Col < Width; Col++)
        {
            GLint Px = X + Col;
            ULONG Pixel = 0u;
            GLfloat R = 0.0f, G = 0.0f, B = 0.0f, A = 0.0f;
            if (Px >= 0 && Py >= 0 && Px < (GLint)Context->Width && Py < (GLint)Context->Height)
            {
                Pixel = Context->BackBuffer[(SIZE_T)Py * Context->Width + (SIZE_T)Px];
                R = (GLfloat)((Pixel >> 16) & 0xFFu) / 255.0f;
                G = (GLfloat)((Pixel >> 8) & 0xFFu) / 255.0f;
                B = (GLfloat)(Pixel & 0xFFu) / 255.0f;
                A = (GLfloat)((Pixel >> 24) & 0xFFu) / 255.0f;
            }
            if (Format == GL_DEPTH_COMPONENT)
            {
                if (Px >= 0 && Py >= 0 && Px < (GLint)Context->Width && Py < (GLint)Context->Height &&
                    Native->Depth.Buffer != NULL)
                {
                    R = (GLfloat)Native->Depth.Buffer[(SIZE_T)Py * Native->Depth.Width + (SIZE_T)Px] /
                        4294967295.0f;
                }
                else
                    R = 1.0f;
            }
            if (Type == GL_FLOAT)
            {
                GLfloat *F = (GLfloat *)Out;
                if (Format == GL_RGBA || Format == GL_BGRA)
                {
                    F[0] = (Format == GL_BGRA) ? B : R;
                    F[1] = G;
                    F[2] = (Format == GL_BGRA) ? R : B;
                    F[3] = A;
                }
                else if (Format == GL_RGB || Format == GL_BGR)
                {
                    F[0] = (Format == GL_BGR) ? B : R;
                    F[1] = G;
                    F[2] = (Format == GL_BGR) ? R : B;
                }
                else if (Format == GL_ALPHA)
                    F[0] = A;
                else
                    F[0] = R;
            }
            else
            {
                if (Type == GL_UNSIGNED_INT_24_8)
                {
                    *(GLuint *)Out = ((GLuint)(min(max(R, 0.0f), 1.0f) * 16777215.0f) << 8);
                }
                else if (Format == GL_RGBA || Format == GL_BGRA)
                {
                    Out[0] = Ps4OglFloatToByte((Format == GL_BGRA) ? B : R);
                    Out[1] = Ps4OglFloatToByte(G);
                    Out[2] = Ps4OglFloatToByte((Format == GL_BGRA) ? R : B);
                    Out[3] = Ps4OglFloatToByte(A);
                }
                else if (Format == GL_RGB || Format == GL_BGR)
                {
                    Out[0] = Ps4OglFloatToByte((Format == GL_BGR) ? B : R);
                    Out[1] = Ps4OglFloatToByte(G);
                    Out[2] = Ps4OglFloatToByte((Format == GL_BGR) ? R : B);
                }
                else if (Format == GL_ALPHA)
                    Out[0] = Ps4OglFloatToByte(A);
                else if (Format == GL_STENCIL_INDEX)
                    Out[0] = 0;
                else
                    Out[0] = Ps4OglFloatToByte(R);
            }
            Out += BytesPerPixel;
        }
    }
    return TRUE;
}

static void APIENTRY
Ps4OglApiReadPixels(
    GLint X,
    GLint Y,
    GLsizei Width,
    GLsizei Height,
    GLenum Format,
    GLenum Type,
    GLvoid *Pixels)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL || !Ps4OglSatisfyQueuedSync(Context))
        return;
    if (Context != NULL &&
        (Format == GL_DEPTH_COMPONENT || Format == GL_STENCIL_INDEX || Format == GL_DEPTH_STENCIL) &&
        Ps4OglReadHwDepthStencil(Context, X, Y, Width, Height, Format, Type, Pixels))
    {
        return;
    }
    if (Context != NULL && Context->FboState != NULL &&
        Ps4OglFboHandleReadPixels(Context->FboState, X, Y, Width, Height, Format, Type, Pixels))
    {
        return;
    }
    if (Context != NULL)
        Ps4OglSyncHwToBackBuffer(Context);
    if (Context != NULL)
        Ps4OglReadDefaultPixelsNative(Context, X, Y, Width, Height, Format, Type, Pixels);
}

static BOOL
Ps4OglHandleExtraFloatv(
    _In_ GLenum Pname,
    _Out_ GLdouble *OutVals,
    _Out_ ULONG *OutCount)
{
    switch (Pname)
    {
        case GL_ALIASED_POINT_SIZE_RANGE:
        case GL_SMOOTH_POINT_SIZE_RANGE:
            OutVals[0] = 1.0;
            OutVals[1] = 64.0;
            *OutCount = 2u;
            return TRUE;
        case GL_ALIASED_LINE_WIDTH_RANGE:
        case GL_SMOOTH_LINE_WIDTH_RANGE:
            OutVals[0] = 1.0;
            OutVals[1] = 16.0;
            *OutCount = 2u;
            return TRUE;
        case GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT:
            OutVals[0] = 16.0;
            *OutCount = 1u;
            return TRUE;
        case GL_MAX_TEXTURE_LOD_BIAS:
            OutVals[0] = 16.0;
            *OutCount = 1u;
            return TRUE;
        default:
            return FALSE;
    }
}

static BOOL
Ps4OglHandleNativeStatev(
    _In_ const PS4OGL_NATIVE_STATE *Native,
    _In_ GLenum Pname,
    _Out_writes_to_(16, *OutCount) GLdouble *OutVals,
    _Out_ ULONG *OutCount)
{
    const GLfloat *Matrix = NULL;
    ULONG I;

    *OutCount = 0u;
    if (Native == NULL)
        return FALSE;
    switch (Pname)
    {
        case GL_COLOR_CLEAR_VALUE:
            for (I = 0u; I < 4u; I++) OutVals[I] = Native->Color.ClearColor[I];
            *OutCount = 4u;
            return TRUE;
        case GL_CURRENT_COLOR:
            for (I = 0u; I < 4u; I++) OutVals[I] = Native->Current.Color[I];
            *OutCount = 4u;
            return TRUE;
        case GL_CURRENT_NORMAL:
            for (I = 0u; I < 3u; I++) OutVals[I] = Native->Current.Normal[I];
            *OutCount = 3u;
            return TRUE;
        case GL_CURRENT_TEXTURE_COORDS:
            for (I = 0u; I < 4u; I++) OutVals[I] = Native->Current.TexCoord[I];
            *OutCount = 4u;
            return TRUE;
        case GL_COLOR_WRITEMASK:
            OutVals[0] = (Native->Color.ColorMask & 8u) != 0u;
            OutVals[1] = (Native->Color.ColorMask & 4u) != 0u;
            OutVals[2] = (Native->Color.ColorMask & 2u) != 0u;
            OutVals[3] = (Native->Color.ColorMask & 1u) != 0u;
            *OutCount = 4u;
            return TRUE;
        case GL_DEPTH_RANGE:
            OutVals[0] = Native->Viewport.Near;
            OutVals[1] = Native->Viewport.Far;
            *OutCount = 2u;
            return TRUE;
        case GL_VIEWPORT:
            OutVals[0] = Native->Viewport.X;
            OutVals[1] = Native->Viewport.Y;
            OutVals[2] = Native->Viewport.Width;
            OutVals[3] = Native->Viewport.Height;
            *OutCount = 4u;
            return TRUE;
        case GL_SCISSOR_BOX:
            OutVals[0] = Native->Scissor.X;
            OutVals[1] = Native->Scissor.Y;
            OutVals[2] = Native->Scissor.Width;
            OutVals[3] = Native->Scissor.Height;
            *OutCount = 4u;
            return TRUE;
        case GL_MATRIX_MODE:
            OutVals[0] = Native->MatrixMode;
            *OutCount = 1u;
            return TRUE;
        case GL_MODELVIEW_MATRIX: Matrix = Native->ModelViewMatrix; break;
        case GL_PROJECTION_MATRIX: Matrix = Native->ProjectionMatrix; break;
        case GL_TEXTURE_MATRIX: Matrix = Native->TextureMatrix; break;
        case GL_COLOR_MATRIX: Matrix = Native->ColorMatrix; break;
        case GL_DEPTH_WRITEMASK:
            OutVals[0] = Native->Depth.Mask;
            *OutCount = 1u;
            return TRUE;
        case GL_DEPTH_CLEAR_VALUE:
            OutVals[0] = Native->Depth.Clear;
            *OutCount = 1u;
            return TRUE;
        case GL_DEPTH_FUNC:
            OutVals[0] = Native->Depth.Func;
            *OutCount = 1u;
            return TRUE;
        case GL_STENCIL_CLEAR_VALUE:
            OutVals[0] = Native->Stencil.Clear;
            *OutCount = 1u;
            return TRUE;
        case GL_STENCIL_REF:
            OutVals[0] = Native->Stencil.Ref;
            *OutCount = 1u;
            return TRUE;
        case GL_STENCIL_WRITEMASK:
            OutVals[0] = Native->Stencil.WriteMask;
            *OutCount = 1u;
            return TRUE;
        case GL_STENCIL_FUNC:
            OutVals[0] = Native->Stencil.Function;
            *OutCount = 1u;
            return TRUE;
        case GL_BLEND_SRC:
            OutVals[0] = Native->Color.BlendSrc;
            *OutCount = 1u;
            return TRUE;
        case GL_BLEND_DST:
            OutVals[0] = Native->Color.BlendDst;
            *OutCount = 1u;
            return TRUE;
        case GL_DRAW_BUFFER:
            OutVals[0] = Native->Color.DrawBuffer;
            *OutCount = 1u;
            return TRUE;
        case GL_READ_BUFFER:
            OutVals[0] = Native->Color.ReadBuffer;
            *OutCount = 1u;
            return TRUE;
        case GL_LINE_WIDTH:
            OutVals[0] = Native->Polygon.LineWidth;
            *OutCount = 1u;
            return TRUE;
        case GL_POINT_SIZE:
            OutVals[0] = Native->Polygon.PointSize;
            *OutCount = 1u;
            return TRUE;
        case GL_PACK_ALIGNMENT:
            OutVals[0] = Native->Pack.Alignment;
            *OutCount = 1u;
            return TRUE;
        case GL_PACK_ROW_LENGTH:
            OutVals[0] = Native->Pack.RowLength;
            *OutCount = 1u;
            return TRUE;
        case GL_PACK_SKIP_ROWS:
            OutVals[0] = Native->Pack.SkipRows;
            *OutCount = 1u;
            return TRUE;
        case GL_PACK_SKIP_PIXELS:
            OutVals[0] = Native->Pack.SkipPixels;
            *OutCount = 1u;
            return TRUE;
        case GL_UNPACK_ALIGNMENT:
            OutVals[0] = Native->Unpack.Alignment;
            *OutCount = 1u;
            return TRUE;
        case GL_UNPACK_ROW_LENGTH:
            OutVals[0] = Native->Unpack.RowLength;
            *OutCount = 1u;
            return TRUE;
        case GL_UNPACK_SKIP_ROWS:
            OutVals[0] = Native->Unpack.SkipRows;
            *OutCount = 1u;
            return TRUE;
        case GL_UNPACK_SKIP_PIXELS:
            OutVals[0] = Native->Unpack.SkipPixels;
            *OutCount = 1u;
            return TRUE;
        default:
            return FALSE;
    }
    for (I = 0u; I < 16u; I++)
        OutVals[I] = Matrix[I];
    *OutCount = 16u;
    return TRUE;
}

static void APIENTRY
Ps4OglApiGetIntegerv(GLenum Pname, GLint *Params)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    GLfloat Color[4];
    GLdouble Extra[16];
    ULONG ExtraCount = 0u;

    if (Context != NULL && Params != NULL)
    {
        if (Pname == GL_BLEND_COLOR && Ps4OglGl3GetBlendColor(Context->Gl3State, Color))
        {
            for (ULONG I = 0; I < ARRAYSIZE(Color); ++I)
                Params[I] = Color[I] >= 1.0f ? INT_MAX :
                            Color[I] <= -1.0f ? INT_MIN :
                            (GLint)((GLdouble)Color[I] * 2147483647.0);
            return;
        }
        if (Context->FboState != NULL &&
            Ps4OglFboHandleGetIntegerv(Context->FboState, Pname, Params))
        {
            return;
        }
        if (Context->Gl3State != NULL &&
            Ps4OglGl3HandleGetIntegerv(Context->Gl3State, Pname, Params))
        {
            return;
        }
        if (Ps4OglHandleExtraFloatv(Pname, Extra, &ExtraCount))
        {
            ULONG I;
            for (I = 0u; I < ExtraCount; I++)
                Params[I] = (GLint)Extra[I];
            return;
        }
    }
    if (Context != NULL && Params != NULL &&
        Ps4OglHandleNativeStatev(&Context->Native, Pname, Extra, &ExtraCount))
    {
        for (ULONG I = 0u; I < ExtraCount; I++)
        {
            Params[I] = Extra[I] >= INT_MAX ? INT_MAX :
                        Extra[I] <= INT_MIN ? INT_MIN : (GLint)Extra[I];
        }
        return;
    }
    Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(), GL_INVALID_ENUM, "glGetIntegerv");
}

static void APIENTRY
Ps4OglApiGetFloatv(GLenum Pname, GLfloat *Params)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    GLint Val = 0;
    GLdouble Extra[16];
    ULONG ExtraCount = 0u;

    if (Context != NULL && Params != NULL)
    {
        if (Pname == GL_BLEND_COLOR && Ps4OglGl3GetBlendColor(Context->Gl3State, Params))
            return;
        if (Ps4OglHandleExtraFloatv(Pname, Extra, &ExtraCount))
        {
            ULONG I;
            for (I = 0u; I < ExtraCount; I++)
                Params[I] = (GLfloat)Extra[I];
            return;
        }
        if (Context->FboState != NULL &&
            Ps4OglFboHandleGetIntegerv(Context->FboState, Pname, &Val))
        {
            *Params = (GLfloat)Val;
            return;
        }
        if (Context->Gl3State != NULL &&
            Ps4OglGl3HandleGetIntegerv(Context->Gl3State, Pname, &Val))
        {
            *Params = (GLfloat)Val;
            return;
        }
    }
    if (Context != NULL && Params != NULL &&
        Ps4OglHandleNativeStatev(&Context->Native, Pname, Extra, &ExtraCount))
    {
        for (ULONG I = 0u; I < ExtraCount; I++)
            Params[I] = (GLfloat)Extra[I];
        return;
    }
    Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(), GL_INVALID_ENUM, "glGetFloatv");
}

static void APIENTRY
Ps4OglApiGetDoublev(GLenum Pname, GLdouble *Params)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    GLfloat Color[4];
    GLint Val = 0;
    GLdouble Extra[16];
    ULONG ExtraCount = 0u;

    if (Context != NULL && Params != NULL)
    {
        if (Pname == GL_BLEND_COLOR && Ps4OglGl3GetBlendColor(Context->Gl3State, Color))
        {
            for (ULONG I = 0; I < ARRAYSIZE(Color); ++I)
                Params[I] = Color[I];
            return;
        }
        if (Ps4OglHandleExtraFloatv(Pname, Extra, &ExtraCount))
        {
            ULONG I;
            for (I = 0u; I < ExtraCount; I++)
                Params[I] = Extra[I];
            return;
        }
        if (Context->FboState != NULL &&
            Ps4OglFboHandleGetIntegerv(Context->FboState, Pname, &Val))
        {
            *Params = (GLdouble)Val;
            return;
        }
        if (Context->Gl3State != NULL &&
            Ps4OglGl3HandleGetIntegerv(Context->Gl3State, Pname, &Val))
        {
            *Params = (GLdouble)Val;
            return;
        }
    }
    if (Context != NULL && Params != NULL &&
        Ps4OglHandleNativeStatev(&Context->Native, Pname, Extra, &ExtraCount))
    {
        CopyMemory(Params, Extra, ExtraCount * sizeof(GLdouble));
        return;
    }
    Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(), GL_INVALID_ENUM, "glGetDoublev");
}

static void APIENTRY
Ps4OglApiGetBooleanv(GLenum Pname, GLboolean *Params)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    GLfloat Color[4];
    GLint Val = 0;

    if (Context != NULL && Params != NULL)
    {
        if (Pname == GL_BLEND_COLOR && Ps4OglGl3GetBlendColor(Context->Gl3State, Color))
        {
            for (ULONG I = 0; I < ARRAYSIZE(Color); ++I)
                Params[I] = Color[I] != 0.0f ? GL_TRUE : GL_FALSE;
            return;
        }
        if (Context->FboState != NULL &&
            Ps4OglFboHandleGetIntegerv(Context->FboState, Pname, &Val))
        {
            *Params = (Val != 0) ? GL_TRUE : GL_FALSE;
            return;
        }
        if (Context->Gl3State != NULL &&
            Ps4OglGl3HandleGetIntegerv(Context->Gl3State, Pname, &Val))
        {
            *Params = (Val != 0) ? GL_TRUE : GL_FALSE;
            return;
        }
    }
    if (Context != NULL && Params != NULL)
    {
        GLdouble NativeValues[16];
        ULONG Count = 0u;
        if (Ps4OglHandleNativeStatev(&Context->Native, Pname, NativeValues, &Count))
        {
            for (ULONG I = 0u; I < Count; I++)
                Params[I] = NativeValues[I] != 0.0 ? GL_TRUE : GL_FALSE;
            return;
        }
    }
    Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(), GL_INVALID_ENUM, "glGetBooleanv");
}

static void APIENTRY
Ps4OglApiPixelStorei(GLenum Pname, GLint Param)
{
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
    Ps4OglFbo_glPixelStorei(Pname, Param);
    if (Native == NULL)
        return;
    if (Native->InsideBeginEnd)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, "glPixelStorei");
        return;
    }
    switch (Pname)
    {
        case GL_UNPACK_SWAP_BYTES: Native->Unpack.SwapBytes = Param != 0; break;
        case GL_UNPACK_ROW_LENGTH:
            if (Param < 0) Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glPixelStorei");
            else Native->Unpack.RowLength = Param;
            break;
        case GL_UNPACK_SKIP_ROWS:
            if (Param < 0) Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glPixelStorei");
            else Native->Unpack.SkipRows = Param;
            break;
        case GL_UNPACK_SKIP_PIXELS:
            if (Param < 0) Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glPixelStorei");
            else Native->Unpack.SkipPixels = Param;
            break;
        case GL_UNPACK_ALIGNMENT:
            if (Param == 1 || Param == 2 || Param == 4 || Param == 8)
                Native->Unpack.Alignment = Param;
            else
                Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glPixelStorei");
            break;
        case GL_PACK_SWAP_BYTES: Native->Pack.SwapBytes = Param != 0; break;
        case GL_PACK_ROW_LENGTH:
            if (Param < 0) Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glPixelStorei");
            else Native->Pack.RowLength = Param;
            break;
        case GL_PACK_SKIP_ROWS:
            if (Param < 0) Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glPixelStorei");
            else Native->Pack.SkipRows = Param;
            break;
        case GL_PACK_SKIP_PIXELS:
            if (Param < 0) Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glPixelStorei");
            else Native->Pack.SkipPixels = Param;
            break;
        case GL_PACK_ALIGNMENT:
            if (Param == 1 || Param == 2 || Param == 4 || Param == 8)
                Native->Pack.Alignment = Param;
            else
                Ps4OglNativeSetError(Native, GL_INVALID_VALUE, "glPixelStorei");
            break;
        case GL_UNPACK_LSB_FIRST:
        case GL_PACK_LSB_FIRST:
            break;
        default:
            break;
    }
}

static void APIENTRY
Ps4OglApiPixelStoref(GLenum Pname, GLfloat Param)
{
    Ps4OglApiPixelStorei(Pname, (GLint)Param);
}

static void APIENTRY
Ps4OglApiDrawBuffer(GLenum Mode)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (!Ps4OglFboSetDrawBuffer(Mode))
        return;
    if (Context != NULL &&
        (Context->FboState == NULL || Ps4OglFboGetDrawBinding(Context->FboState) == 0u))
    {
        if (Context->CoreProfile)
        {
            if (Mode == GL_FRONT_LEFT)
                Mode = GL_FRONT;
            else if (Mode == GL_BACK_LEFT)
                Mode = GL_BACK;
            else if (Mode == GL_LEFT)
                Mode = GL_FRONT_AND_BACK;
        }
        if (Mode == GL_NONE || Mode == GL_FRONT || Mode == GL_BACK ||
            Mode == GL_FRONT_AND_BACK || Mode == GL_LEFT || Mode == GL_RIGHT)
        {
            Context->BufferMode = Mode;
            Context->Native.Color.DrawBuffer = Mode;
            Context->HasIndexedColorMasks = FALSE;
            Context->HasIndexedBlendEnables = FALSE;
        }
    }
}

static void APIENTRY
Ps4OglApiReadBuffer(GLenum Mode)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (!Ps4OglFboSetReadBuffer(Mode))
        return;
    if (Context != NULL &&
        (Context->FboState == NULL || Ps4OglFboGetReadBinding(Context->FboState) == 0u))
    {
        if (Context->CoreProfile)
        {
            if (Mode == GL_LEFT || Mode == GL_FRONT_LEFT || Mode == GL_FRONT_AND_BACK)
                Mode = GL_FRONT;
            else if (Mode == GL_BACK_LEFT)
                Mode = GL_BACK;
        }
        if (Mode == GL_FRONT || Mode == GL_BACK || Mode == GL_LEFT || Mode == GL_RIGHT)
        {
            Context->Native.Color.ReadBuffer = Mode;
        }
    }
}

static void APIENTRY
Ps4OglApiGetTexLevelParameterfv(
    GLenum Target,
    GLint Level,
    GLenum Pname,
    GLfloat *Params)
{
    GLint Val = 0;
    if (Params == NULL)
        return;
    if (Target == GL_TEXTURE_BUFFER)
    {
        PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
        if (!State || !Ps4OglFboGetBufferTextureParameter(State, Level, Pname, &Val))
            return;
    }
    else if (Target == GL_TEXTURE_2D_MULTISAMPLE || Target == GL_TEXTURE_2D_MULTISAMPLE_ARRAY ||
             Target == GL_PROXY_TEXTURE_2D_MULTISAMPLE || Target == GL_PROXY_TEXTURE_2D_MULTISAMPLE_ARRAY)
    {
        PPS4OGL_FBO_STATE State = Ps4OglGetCurrentFboState();
        if (!State || !Ps4OglFboGetMultisampleTextureParameter(State, Target, Level, Pname, &Val))
            return;
    }
    else
    {
        Ps4OglFbo_glGetTexLevelParameteriv(Target, Level, Pname, &Val);
    }
    *Params = (GLfloat)Val;
}

static void APIENTRY
Ps4OglApiDrawArrays(GLenum Mode, GLint First, GLsizei Count)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context != NULL)
    {
        if (Context->Native.InsideBeginEnd)
        {
            Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
            return;
        }
        Ps4OglRefreshDrawable(Context);
        if (Context->Gl3State != NULL &&
            Ps4OglGl3HandleDrawArrays(Context->Gl3State, Mode, First, Count))
        {
            return;
        }
        if (Context->CoreProfile)
            return;
        if (Ps4OglTryGl1DrawArraysHw(Context, Mode, First, Count))
            return;
    }
    if (Context != NULL)
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawArrays");
}

static void APIENTRY
Ps4OglApiDrawElements(GLenum Mode, GLsizei Count, GLenum Type, const GLvoid *Indices)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context != NULL)
    {
        if (Context->Native.InsideBeginEnd)
        {
            Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawElements");
            return;
        }
        Ps4OglRefreshDrawable(Context);
        if (Context->Gl3State != NULL &&
            Ps4OglGl3HandleDrawElements(Context->Gl3State, Mode, Count, Type, Indices))
        {
            return;
        }
        if (Context->CoreProfile)
            return;
        if (Ps4OglTryGl1DrawElementsNative(Context, Mode, Count, Type, Indices))
            return;
    }
    if (Context != NULL)
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glDrawElements");
}

BOOL
Ps4OglValidateMultiDraw(
    GLsizei DrawCount, const GLsizei *Count, const GLvoid *Ranges, LPCSTR Where)
{
    PPS4OGL_NATIVE_STATE Native = Ps4OglGetCurrentNativeState();
    GLsizei I;
    if (Native == NULL)
        return FALSE;
    if (Native->InsideBeginEnd)
    {
        Ps4OglNativeSetError(Native, GL_INVALID_OPERATION, Where);
        return FALSE;
    }
    if (DrawCount < 0 || (DrawCount > 0 && (Count == NULL || Ranges == NULL)))
    {
        Ps4OglNativeSetError(Native, GL_INVALID_VALUE, Where);
        return FALSE;
    }
    for (I = 0; I < DrawCount; ++I)
    {
        if (Count[I] < 0)
        {
            Ps4OglNativeSetError(Native, GL_INVALID_VALUE, Where);
            return FALSE;
        }
    }
    return TRUE;
}

static void APIENTRY
Ps4OglApiMultiDrawArrays(
    GLenum Mode, const GLint *First, const GLsizei *Count, GLsizei DrawCount)
{
    GLsizei I;
    BOOL Empty = TRUE;
    if (!Ps4OglValidateMultiDraw(DrawCount, Count, First, "glMultiDrawArrays"))
        return;
    for (I = 0; I < DrawCount; ++I)
    {
        if (Count[I] == 0)
            continue;
        Ps4OglApiDrawArrays(Mode, First[I], Count[I]);
        Empty = FALSE;
    }
    if (Empty)
        Ps4OglApiDrawArrays(Mode, 0, 0);
}

static void APIENTRY
Ps4OglApiMultiDrawElements(
    GLenum Mode, const GLsizei *Count, GLenum Type,
    const GLvoid *const *Indices, GLsizei DrawCount)
{
    GLsizei I;
    BOOL Empty = TRUE;
    if (!Ps4OglValidateMultiDraw(DrawCount, Count, Indices, "glMultiDrawElements"))
        return;
    for (I = 0; I < DrawCount; ++I)
    {
        if (Count[I] == 0)
            continue;
        Ps4OglApiDrawElements(Mode, Count[I], Type, Indices[I]);
        Empty = FALSE;
    }
    if (Empty)
        Ps4OglApiDrawElements(Mode, 0, Type, NULL);
}

static void
Ps4OglRejectRemovedCoreCommand(const char *Where)
{
    Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(), GL_INVALID_OPERATION, Where);
}

static BOOL
Ps4OglCurrentCanChangeState(
    _Out_ PPS4OGL_NATIVE_STATE *OutState,
    _In_ LPCSTR Where)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    *OutState = State;
    if (State == NULL)
        return FALSE;
    if (State->InsideBeginEnd)
    {
        Ps4OglNativeSetError(State, GL_INVALID_OPERATION, Where);
        return FALSE;
    }
    return TRUE;
}

static void APIENTRY
Ps4OglApiClearColor(GLclampf Red, GLclampf Green, GLclampf Blue, GLclampf Alpha)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glClearColor"))
        return;
    /* Float targets take the unclamped value; normalized clears clamp when they encode it. */
    State->Color.ClearColor[0] = Red;
    State->Color.ClearColor[1] = Green;
    State->Color.ClearColor[2] = Blue;
    State->Color.ClearColor[3] = Alpha;
    {
        PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
        Context->ClearColorArgb = Ps4OglPackArgb(
            Ps4OglFloatToByte(State->Color.ClearColor[0]),
            Ps4OglFloatToByte(State->Color.ClearColor[1]),
            Ps4OglFloatToByte(State->Color.ClearColor[2]),
            Ps4OglFloatToByte(State->Color.ClearColor[3]));
    }
}

static void APIENTRY
Ps4OglApiClearDepth(GLclampd Depth)
{
    PPS4OGL_NATIVE_STATE State;
    if (Ps4OglCurrentCanChangeState(&State, "glClearDepth"))
        State->Depth.Clear = Depth < 0.0 ? 0.0 : Depth > 1.0 ? 1.0 : Depth;
}

static void APIENTRY
Ps4OglApiClearStencil(GLint S)
{
    PPS4OGL_NATIVE_STATE State;
    if (Ps4OglCurrentCanChangeState(&State, "glClearStencil"))
        State->Stencil.Clear = S;
}

static void APIENTRY
Ps4OglApiDepthMask(GLboolean Flag)
{
    PPS4OGL_NATIVE_STATE State;
    if (Ps4OglCurrentCanChangeState(&State, "glDepthMask"))
        State->Depth.Mask = Flag;
}

static void APIENTRY
Ps4OglApiStencilMask(GLuint Mask)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glStencilMask"))
        return;
    State->Stencil.WriteMask = Mask;
    State->Stencil.BackWriteMask = Mask;
}

static BOOL
Ps4OglValidDepthFunc(GLenum Func)
{
    return Func == GL_NEVER || Func == GL_LESS || Func == GL_EQUAL ||
           Func == GL_LEQUAL || Func == GL_GREATER || Func == GL_NOTEQUAL ||
           Func == GL_GEQUAL || Func == GL_ALWAYS;
}

static void APIENTRY
Ps4OglApiDepthFunc(GLenum Func)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glDepthFunc"))
        return;
    if (!Ps4OglValidDepthFunc(Func))
        Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glDepthFunc");
    else
        State->Depth.Func = Func;
}

static void APIENTRY
Ps4OglApiStencilFunc(GLenum Func, GLint Ref, GLuint Mask)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glStencilFunc"))
        return;
    if (!Ps4OglValidDepthFunc(Func))
    {
        Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glStencilFunc");
        return;
    }
    State->Stencil.Function = State->Stencil.BackFunction = Func;
    State->Stencil.Ref = State->Stencil.BackRef = Ref;
    State->Stencil.ValueMask = State->Stencil.BackValueMask = Mask;
}

static BOOL
Ps4OglValidStencilOp(GLenum Op)
{
    return Op == GL_KEEP || Op == GL_ZERO || Op == GL_REPLACE || Op == GL_INCR ||
           Op == GL_DECR || Op == GL_INVERT || Op == GL_INCR_WRAP || Op == GL_DECR_WRAP;
}

static void APIENTRY
Ps4OglApiStencilOp(GLenum Fail, GLenum ZFail, GLenum ZPass)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glStencilOp"))
        return;
    if (!Ps4OglValidStencilOp(Fail) || !Ps4OglValidStencilOp(ZFail) ||
        !Ps4OglValidStencilOp(ZPass))
    {
        Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glStencilOp");
        return;
    }
    State->Stencil.FailFunc = State->Stencil.BackFailFunc = Fail;
    State->Stencil.ZFailFunc = State->Stencil.BackZFailFunc = ZFail;
    State->Stencil.ZPassFunc = State->Stencil.BackZPassFunc = ZPass;
}

static void APIENTRY
Ps4OglApiScissor(GLint X, GLint Y, GLsizei Width, GLsizei Height)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glScissor"))
        return;
    if (Width < 0 || Height < 0)
    {
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glScissor");
        return;
    }
    State->Scissor.X = X;
    State->Scissor.Y = Y;
    State->Scissor.Width = Width;
    State->Scissor.Height = Height;
}

static void APIENTRY
Ps4OglApiViewport(GLint X, GLint Y, GLsizei Width, GLsizei Height)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glViewport"))
        return;
    if (Width < 0 || Height < 0)
    {
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glViewport");
        return;
    }
    State->Viewport.X = X;
    State->Viewport.Y = Y;
    State->Viewport.Width = Width;
    State->Viewport.Height = Height;
}

static void APIENTRY
Ps4OglApiDepthRange(GLclampd Near, GLclampd Far)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glDepthRange"))
        return;
    State->Viewport.Near = Near < 0.0 ? 0.0 : Near > 1.0 ? 1.0 : Near;
    State->Viewport.Far = Far < 0.0 ? 0.0 : Far > 1.0 ? 1.0 : Far;
}

static void APIENTRY
Ps4OglApiCullFace(GLenum Mode)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glCullFace"))
        return;
    if (Mode != GL_FRONT && Mode != GL_BACK && Mode != GL_FRONT_AND_BACK)
        Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glCullFace");
    else
        State->Polygon.CullFaceMode = Mode;
}

static void APIENTRY
Ps4OglApiFrontFace(GLenum Mode)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glFrontFace"))
        return;
    if (Mode != GL_CW && Mode != GL_CCW)
        Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glFrontFace");
    else
        State->Polygon.FrontFace = Mode;
}

static void APIENTRY
Ps4OglApiPolygonMode(GLenum Face, GLenum Mode)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glPolygonMode"))
        return;
    if ((Face != GL_FRONT && Face != GL_BACK && Face != GL_FRONT_AND_BACK) ||
        (Mode != GL_POINT && Mode != GL_LINE && Mode != GL_FILL))
    {
        Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glPolygonMode");
        return;
    }
    if (Face == GL_FRONT || Face == GL_FRONT_AND_BACK)
        State->Polygon.FrontMode = Mode;
    if (Face == GL_BACK || Face == GL_FRONT_AND_BACK)
        State->Polygon.BackMode = Mode;
    State->Polygon.Unfilled =
        State->Polygon.FrontMode != GL_FILL || State->Polygon.BackMode != GL_FILL;
}

static void APIENTRY
Ps4OglApiPointSize(GLfloat Size)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glPointSize"))
        return;
    if (Size <= 0.0f)
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glPointSize");
    else
        State->Polygon.PointSize = Size;
}

static void APIENTRY
Ps4OglApiLineWidth(GLfloat Width)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glLineWidth"))
        return;
    if (Width <= 0.0f)
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glLineWidth");
    else
        State->Polygon.LineWidth = Width;
}

static void APIENTRY
Ps4OglApiPolygonOffset(GLfloat Factor, GLfloat Units)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glPolygonOffset"))
        return;
    State->Polygon.OffsetFactor = Factor;
    State->Polygon.OffsetUnits = Units;
    State->Polygon.OffsetAny = Factor != 0.0f || Units != 0.0f;
}

static void APIENTRY
Ps4OglApiShadeModel(GLenum Mode)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glShadeModel"))
        return;
    if (Mode != GL_FLAT && Mode != GL_SMOOTH)
        Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glShadeModel");
    else
        State->Light.ShadeModel = Mode;
}

static void APIENTRY
Ps4OglApiMatrixMode(GLenum Mode)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glMatrixMode"))
        return;
    if (Mode != GL_MODELVIEW && Mode != GL_PROJECTION &&
        Mode != GL_TEXTURE && Mode != GL_COLOR)
    {
        Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glMatrixMode");
        return;
    }
    State->MatrixMode = Mode;
}

static void
Ps4OglLoadIdentityMatrix(GLfloat *Matrix)
{
    ZeroMemory(Matrix, 16u * sizeof(GLfloat));
    Matrix[0] = Matrix[5] = Matrix[10] = Matrix[15] = 1.0f;
}

static void APIENTRY
Ps4OglApiLoadIdentity(void)
{
    PPS4OGL_NATIVE_STATE State;
    if (Ps4OglCurrentCanChangeState(&State, "glLoadIdentity"))
        Ps4OglLoadIdentityMatrix(Ps4OglNativeCurrentMatrix(State));
}

static void APIENTRY
Ps4OglApiLoadMatrixf(const GLfloat *Matrix)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glLoadMatrixf"))
        return;
    if (Matrix == NULL)
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glLoadMatrixf");
    else
        CopyMemory(Ps4OglNativeCurrentMatrix(State), Matrix, 16u * sizeof(GLfloat));
}

static void APIENTRY
Ps4OglApiLoadMatrixd(const GLdouble *Matrix)
{
    GLfloat FloatMatrix[16];
    ULONG I;
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glLoadMatrixd") || Matrix == NULL)
    {
        if (Matrix == NULL)
            Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(), GL_INVALID_VALUE, "glLoadMatrixd");
        return;
    }
    for (I = 0u; I < 16u; I++) FloatMatrix[I] = (GLfloat)Matrix[I];
    CopyMemory(Ps4OglNativeCurrentMatrix(State), FloatMatrix, sizeof(FloatMatrix));
}

static void APIENTRY
Ps4OglApiMultMatrixf(const GLfloat *Matrix)
{
    PPS4OGL_NATIVE_STATE State;
    if (!Ps4OglCurrentCanChangeState(&State, "glMultMatrixf"))
        return;
    if (Matrix == NULL)
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glMultMatrixf");
    else
        Ps4OglNativeMultiplyMatrix(State, Matrix);
}

static void APIENTRY
Ps4OglApiMultMatrixd(const GLdouble *Matrix)
{
    GLfloat FloatMatrix[16];
    PPS4OGL_NATIVE_STATE State;
    ULONG I;
    if (!Ps4OglCurrentCanChangeState(&State, "glMultMatrixd"))
        return;
    if (Matrix == NULL)
    {
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glMultMatrixd");
        return;
    }
    for (I = 0u; I < 16u; I++) FloatMatrix[I] = (GLfloat)Matrix[I];
    Ps4OglNativeMultiplyMatrix(State, FloatMatrix);
}

static void
Ps4OglApiTranslatefImpl(GLfloat X, GLfloat Y, GLfloat Z)
{
    GLfloat Matrix[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        X, Y, Z, 1.0f
    };
    PPS4OGL_NATIVE_STATE State;
    if (Ps4OglCurrentCanChangeState(&State, "glTranslatef"))
        Ps4OglNativeMultiplyMatrix(State, Matrix);
}

static void APIENTRY
Ps4OglApiTranslatef(GLfloat X, GLfloat Y, GLfloat Z)
{
    Ps4OglApiTranslatefImpl(X, Y, Z);
}

static void APIENTRY
Ps4OglApiTranslated(GLdouble X, GLdouble Y, GLdouble Z)
{
    Ps4OglApiTranslatefImpl((GLfloat)X, (GLfloat)Y, (GLfloat)Z);
}

static void
Ps4OglApiScalefImpl(GLfloat X, GLfloat Y, GLfloat Z)
{
    GLfloat Matrix[16] = {
        X, 0.0f, 0.0f, 0.0f,
        0.0f, Y, 0.0f, 0.0f,
        0.0f, 0.0f, Z, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    PPS4OGL_NATIVE_STATE State;
    if (Ps4OglCurrentCanChangeState(&State, "glScalef"))
        Ps4OglNativeMultiplyMatrix(State, Matrix);
}

static void APIENTRY
Ps4OglApiScalef(GLfloat X, GLfloat Y, GLfloat Z)
{
    Ps4OglApiScalefImpl(X, Y, Z);
}

static void APIENTRY
Ps4OglApiScaled(GLdouble X, GLdouble Y, GLdouble Z)
{
    Ps4OglApiScalefImpl((GLfloat)X, (GLfloat)Y, (GLfloat)Z);
}

static void
Ps4OglApiRotatefImpl(GLfloat Angle, GLfloat X, GLfloat Y, GLfloat Z)
{
    GLfloat Length = sqrtf(X * X + Y * Y + Z * Z);
    GLfloat C, S, Nc, Matrix[16];
    PPS4OGL_NATIVE_STATE State;

    if (!Ps4OglCurrentCanChangeState(&State, "glRotatef"))
        return;
    if (Length == 0.0f)
        return;
    X /= Length; Y /= Length; Z /= Length;
    Angle *= 3.14159265358979323846f / 180.0f;
    C = cosf(Angle);
    S = sinf(Angle);
    Nc = 1.0f - C;
    Matrix[0] = X * X * Nc + C;
    Matrix[1] = Y * X * Nc + Z * S;
    Matrix[2] = X * Z * Nc - Y * S;
    Matrix[3] = 0.0f;
    Matrix[4] = X * Y * Nc - Z * S;
    Matrix[5] = Y * Y * Nc + C;
    Matrix[6] = Y * Z * Nc + X * S;
    Matrix[7] = 0.0f;
    Matrix[8] = X * Z * Nc + Y * S;
    Matrix[9] = Y * Z * Nc - X * S;
    Matrix[10] = Z * Z * Nc + C;
    Matrix[11] = 0.0f;
    Matrix[12] = Matrix[13] = Matrix[14] = 0.0f;
    Matrix[15] = 1.0f;
    Ps4OglNativeMultiplyMatrix(State, Matrix);
}

static void APIENTRY
Ps4OglApiRotatef(GLfloat Angle, GLfloat X, GLfloat Y, GLfloat Z)
{
    Ps4OglApiRotatefImpl(Angle, X, Y, Z);
}

static void APIENTRY
Ps4OglApiRotated(GLdouble Angle, GLdouble X, GLdouble Y, GLdouble Z)
{
    Ps4OglApiRotatefImpl((GLfloat)Angle, (GLfloat)X, (GLfloat)Y, (GLfloat)Z);
}

static void APIENTRY
Ps4OglApiOrtho(GLdouble Left, GLdouble Right, GLdouble Bottom, GLdouble Top,
               GLdouble NearVal, GLdouble FarVal)
{
    GLfloat Matrix[16] = {0};
    PPS4OGL_NATIVE_STATE State;
    GLdouble Rl, Tb, Fn;
    if (!Ps4OglCurrentCanChangeState(&State, "glOrtho"))
        return;
    Rl = Right - Left; Tb = Top - Bottom; Fn = FarVal - NearVal;
    if (Rl == 0.0 || Tb == 0.0 || Fn == 0.0)
    {
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glOrtho");
        return;
    }
    Matrix[0] = (GLfloat)(2.0 / Rl);
    Matrix[5] = (GLfloat)(2.0 / Tb);
    Matrix[10] = (GLfloat)(-2.0 / Fn);
    Matrix[12] = (GLfloat)(-(Right + Left) / Rl);
    Matrix[13] = (GLfloat)(-(Top + Bottom) / Tb);
    Matrix[14] = (GLfloat)(-(FarVal + NearVal) / Fn);
    Matrix[15] = 1.0f;
    Ps4OglNativeMultiplyMatrix(State, Matrix);
}

static void APIENTRY
Ps4OglApiFrustum(GLdouble Left, GLdouble Right, GLdouble Bottom, GLdouble Top,
                 GLdouble NearVal, GLdouble FarVal)
{
    GLfloat Matrix[16] = {0};
    PPS4OGL_NATIVE_STATE State;
    GLdouble Rl, Tb, Fn;
    if (!Ps4OglCurrentCanChangeState(&State, "glFrustum"))
        return;
    Rl = Right - Left; Tb = Top - Bottom; Fn = FarVal - NearVal;
    if (NearVal <= 0.0 || FarVal <= 0.0 || Rl == 0.0 || Tb == 0.0 || Fn == 0.0)
    {
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glFrustum");
        return;
    }
    Matrix[0] = (GLfloat)(2.0 * NearVal / Rl);
    Matrix[5] = (GLfloat)(2.0 * NearVal / Tb);
    Matrix[8] = (GLfloat)((Right + Left) / Rl);
    Matrix[9] = (GLfloat)((Top + Bottom) / Tb);
    Matrix[10] = (GLfloat)(-(FarVal + NearVal) / Fn);
    Matrix[11] = -1.0f;
    Matrix[14] = (GLfloat)(-2.0 * FarVal * NearVal / Fn);
    Ps4OglNativeMultiplyMatrix(State, Matrix);
}

static void APIENTRY
Ps4OglApiPushMatrix(void)
{
    PPS4OGL_NATIVE_STATE State;
    GLfloat *Matrix;
    ULONG *Depth, Limit;
    GLfloat (*Stack)[16];
    if (!Ps4OglCurrentCanChangeState(&State, "glPushMatrix"))
        return;
    switch (State->MatrixMode)
    {
        case GL_PROJECTION:
            Matrix = State->ProjectionMatrix; Stack = State->ProjectionStack;
            Depth = &State->ProjectionStackDepth; Limit = PS4OGL_NATIVE_PROJECTION_STACK; break;
        case GL_TEXTURE:
            Matrix = State->TextureMatrix; Stack = State->TextureStack;
            Depth = &State->TextureStackDepth; Limit = PS4OGL_NATIVE_TEXTURE_STACK; break;
        case GL_COLOR:
            Matrix = State->ColorMatrix; Stack = State->ColorStack;
            Depth = &State->ColorStackDepth; Limit = PS4OGL_NATIVE_COLOR_STACK; break;
        default:
            Matrix = State->ModelViewMatrix; Stack = State->ModelViewStack;
            Depth = &State->ModelViewStackDepth; Limit = PS4OGL_NATIVE_MODELVIEW_STACK; break;
    }
    if (*Depth >= Limit)
    {
        Ps4OglNativeSetError(State, GL_STACK_OVERFLOW, "glPushMatrix");
        return;
    }
    CopyMemory(Stack[*Depth], Matrix, 16u * sizeof(GLfloat));
    (*Depth)++;
}

static void APIENTRY
Ps4OglApiPopMatrix(void)
{
    PPS4OGL_NATIVE_STATE State;
    GLfloat *Matrix;
    ULONG *Depth;
    GLfloat (*Stack)[16];
    if (!Ps4OglCurrentCanChangeState(&State, "glPopMatrix"))
        return;
    switch (State->MatrixMode)
    {
        case GL_PROJECTION:
            Matrix = State->ProjectionMatrix; Stack = State->ProjectionStack;
            Depth = &State->ProjectionStackDepth; break;
        case GL_TEXTURE:
            Matrix = State->TextureMatrix; Stack = State->TextureStack;
            Depth = &State->TextureStackDepth; break;
        case GL_COLOR:
            Matrix = State->ColorMatrix; Stack = State->ColorStack;
            Depth = &State->ColorStackDepth; break;
        default:
            Matrix = State->ModelViewMatrix; Stack = State->ModelViewStack;
            Depth = &State->ModelViewStackDepth; break;
    }
    if (*Depth == 0u)
    {
        Ps4OglNativeSetError(State, GL_STACK_UNDERFLOW, "glPopMatrix");
        return;
    }
    (*Depth)--;
    CopyMemory(Matrix, Stack[*Depth], 16u * sizeof(GLfloat));
}

static void
Ps4OglSetCurrentColor4(
    GLfloat Red,
    GLfloat Green,
    GLfloat Blue,
    GLfloat Alpha)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    if (State == NULL)
        return;
    Red = Red < 0.0f ? 0.0f : Red > 1.0f ? 1.0f : Red;
    Green = Green < 0.0f ? 0.0f : Green > 1.0f ? 1.0f : Green;
    Blue = Blue < 0.0f ? 0.0f : Blue > 1.0f ? 1.0f : Blue;
    Alpha = Alpha < 0.0f ? 0.0f : Alpha > 1.0f ? 1.0f : Alpha;
    State->Current.Color[0] = Red;
    State->Current.Color[1] = Green;
    State->Current.Color[2] = Blue;
    State->Current.Color[3] = Alpha;
    State->Current.ByteColor[0] = Ps4OglFloatToByte(Red);
    State->Current.ByteColor[1] = Ps4OglFloatToByte(Green);
    State->Current.ByteColor[2] = Ps4OglFloatToByte(Blue);
    State->Current.ByteColor[3] = Ps4OglFloatToByte(Alpha);
}

static __inline GLfloat Ps4OglNormalizedB(GLbyte V) { return V < 0 ? (GLfloat)V / 128.0f : (GLfloat)V / 127.0f; }
static __inline GLfloat Ps4OglNormalizedS(GLshort V) { return V < 0 ? (GLfloat)V / 32768.0f : (GLfloat)V / 32767.0f; }
static __inline GLfloat Ps4OglNormalizedI(GLint V) { return V < 0 ? (GLdouble)V / 2147483648.0 : (GLdouble)V / 2147483647.0; }
static __inline GLfloat Ps4OglNormalizedUb(GLubyte V) { return (GLfloat)V / 255.0f; }
static __inline GLfloat Ps4OglNormalizedUs(GLushort V) { return (GLfloat)V / 65535.0f; }
static __inline GLfloat Ps4OglNormalizedUi(GLuint V) { return (GLdouble)V / 4294967295.0; }

#define PS4OGL_DEFINE_COLOR3(Name, Type, Convert) \
    static void APIENTRY Ps4OglApi##Name(Type R, Type G, Type B) \
    { Ps4OglSetCurrentColor4(Convert(R), Convert(G), Convert(B), 1.0f); }
#define PS4OGL_DEFINE_COLOR3V(Name, Type, Convert) \
    static void APIENTRY Ps4OglApi##Name(const Type *V) \
    { if (V != NULL) Ps4OglSetCurrentColor4(Convert(V[0]), Convert(V[1]), Convert(V[2]), 1.0f); }
#define PS4OGL_DEFINE_COLOR4(Name, Type, Convert) \
    static void APIENTRY Ps4OglApi##Name(Type R, Type G, Type B, Type A) \
    { Ps4OglSetCurrentColor4(Convert(R), Convert(G), Convert(B), Convert(A)); }
#define PS4OGL_DEFINE_COLOR4V(Name, Type, Convert) \
    static void APIENTRY Ps4OglApi##Name(const Type *V) \
    { if (V != NULL) Ps4OglSetCurrentColor4(Convert(V[0]), Convert(V[1]), Convert(V[2]), Convert(V[3])); }

#define PS4OGL_COLOR_RAW(V) ((GLfloat)(V))
PS4OGL_DEFINE_COLOR3(Color3b, GLbyte, Ps4OglNormalizedB)
PS4OGL_DEFINE_COLOR3V(Color3bv, GLbyte, Ps4OglNormalizedB)
PS4OGL_DEFINE_COLOR3(Color3d, GLdouble, PS4OGL_COLOR_RAW)
PS4OGL_DEFINE_COLOR3V(Color3dv, GLdouble, PS4OGL_COLOR_RAW)
PS4OGL_DEFINE_COLOR3(Color3f, GLfloat, PS4OGL_COLOR_RAW)
PS4OGL_DEFINE_COLOR3V(Color3fv, GLfloat, PS4OGL_COLOR_RAW)
PS4OGL_DEFINE_COLOR3(Color3i, GLint, Ps4OglNormalizedI)
PS4OGL_DEFINE_COLOR3V(Color3iv, GLint, Ps4OglNormalizedI)
PS4OGL_DEFINE_COLOR3(Color3s, GLshort, Ps4OglNormalizedS)
PS4OGL_DEFINE_COLOR3V(Color3sv, GLshort, Ps4OglNormalizedS)
PS4OGL_DEFINE_COLOR3(Color3ub, GLubyte, Ps4OglNormalizedUb)
PS4OGL_DEFINE_COLOR3V(Color3ubv, GLubyte, Ps4OglNormalizedUb)
PS4OGL_DEFINE_COLOR3(Color3ui, GLuint, Ps4OglNormalizedUi)
PS4OGL_DEFINE_COLOR3V(Color3uiv, GLuint, Ps4OglNormalizedUi)
PS4OGL_DEFINE_COLOR3(Color3us, GLushort, Ps4OglNormalizedUs)
PS4OGL_DEFINE_COLOR3V(Color3usv, GLushort, Ps4OglNormalizedUs)
PS4OGL_DEFINE_COLOR4(Color4b, GLbyte, Ps4OglNormalizedB)
PS4OGL_DEFINE_COLOR4V(Color4bv, GLbyte, Ps4OglNormalizedB)
PS4OGL_DEFINE_COLOR4(Color4d, GLdouble, PS4OGL_COLOR_RAW)
PS4OGL_DEFINE_COLOR4V(Color4dv, GLdouble, PS4OGL_COLOR_RAW)
PS4OGL_DEFINE_COLOR4(Color4f, GLfloat, PS4OGL_COLOR_RAW)
PS4OGL_DEFINE_COLOR4V(Color4fv, GLfloat, PS4OGL_COLOR_RAW)
PS4OGL_DEFINE_COLOR4(Color4i, GLint, Ps4OglNormalizedI)
PS4OGL_DEFINE_COLOR4V(Color4iv, GLint, Ps4OglNormalizedI)
PS4OGL_DEFINE_COLOR4(Color4s, GLshort, Ps4OglNormalizedS)
PS4OGL_DEFINE_COLOR4V(Color4sv, GLshort, Ps4OglNormalizedS)
PS4OGL_DEFINE_COLOR4(Color4ub, GLubyte, Ps4OglNormalizedUb)
PS4OGL_DEFINE_COLOR4V(Color4ubv, GLubyte, Ps4OglNormalizedUb)
PS4OGL_DEFINE_COLOR4(Color4ui, GLuint, Ps4OglNormalizedUi)
PS4OGL_DEFINE_COLOR4V(Color4uiv, GLuint, Ps4OglNormalizedUi)
PS4OGL_DEFINE_COLOR4(Color4us, GLushort, Ps4OglNormalizedUs)
PS4OGL_DEFINE_COLOR4V(Color4usv, GLushort, Ps4OglNormalizedUs)

#undef PS4OGL_DEFINE_COLOR4V
#undef PS4OGL_DEFINE_COLOR4
#undef PS4OGL_DEFINE_COLOR3V
#undef PS4OGL_DEFINE_COLOR3
#undef PS4OGL_COLOR_RAW

static void
Ps4OglSetCurrentNormal(GLfloat X, GLfloat Y, GLfloat Z)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    if (State != NULL)
    {
        GLfloat Length = sqrtf(X * X + Y * Y + Z * Z);
        if (Length != 0.0f)
        {
            State->Current.Normal[0] = X / Length;
            State->Current.Normal[1] = Y / Length;
            State->Current.Normal[2] = Z / Length;
        }
        else
        {
            State->Current.Normal[0] = State->Current.Normal[1] = State->Current.Normal[2] = 0.0f;
        }
    }
}

#define PS4OGL_DEFINE_NORMAL3(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(Type X, Type Y, Type Z) \
    { Ps4OglSetCurrentNormal((GLfloat)X, (GLfloat)Y, (GLfloat)Z); }
#define PS4OGL_DEFINE_NORMAL3V(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(const Type *V) \
    { if (V != NULL) Ps4OglSetCurrentNormal((GLfloat)V[0], (GLfloat)V[1], (GLfloat)V[2]); }
PS4OGL_DEFINE_NORMAL3(Normal3b, GLbyte)
PS4OGL_DEFINE_NORMAL3V(Normal3bv, GLbyte)
PS4OGL_DEFINE_NORMAL3(Normal3d, GLdouble)
PS4OGL_DEFINE_NORMAL3V(Normal3dv, GLdouble)
PS4OGL_DEFINE_NORMAL3(Normal3f, GLfloat)
PS4OGL_DEFINE_NORMAL3V(Normal3fv, GLfloat)
PS4OGL_DEFINE_NORMAL3(Normal3i, GLint)
PS4OGL_DEFINE_NORMAL3V(Normal3iv, GLint)
PS4OGL_DEFINE_NORMAL3(Normal3s, GLshort)
PS4OGL_DEFINE_NORMAL3V(Normal3sv, GLshort)
#undef PS4OGL_DEFINE_NORMAL3V
#undef PS4OGL_DEFINE_NORMAL3

static void
Ps4OglSetCurrentTexCoord(GLfloat S, GLfloat T, GLfloat R, GLfloat Q)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    if (State != NULL)
    {
        State->Current.TexCoord[0] = S;
        State->Current.TexCoord[1] = T;
        State->Current.TexCoord[2] = R;
        State->Current.TexCoord[3] = Q;
    }
}

#define PS4OGL_DEFINE_TEXCOORD1(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(Type S) \
    { Ps4OglSetCurrentTexCoord((GLfloat)S, 0.0f, 0.0f, 1.0f); }
#define PS4OGL_DEFINE_TEXCOORD2(N, Name, Type) \
    static void APIENTRY Ps4OglApi##Name(Type S, Type T) \
    { Ps4OglSetCurrentTexCoord((GLfloat)S, (GLfloat)T, 0.0f, 1.0f); }
#define PS4OGL_DEFINE_TEXCOORD3(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(Type S, Type T, Type R) \
    { Ps4OglSetCurrentTexCoord((GLfloat)S, (GLfloat)T, (GLfloat)R, 1.0f); }
#define PS4OGL_DEFINE_TEXCOORD4(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(Type S, Type T, Type R, Type Q) \
    { Ps4OglSetCurrentTexCoord((GLfloat)S, (GLfloat)T, (GLfloat)R, (GLfloat)Q); }
#define PS4OGL_DEFINE_TEXCOORDV(N, Name, Type) \
    static void APIENTRY Ps4OglApi##Name(const Type *V) \
    { GLfloat C[4] = {0.0f, 0.0f, 0.0f, 1.0f}; \
      if (V != NULL) { ULONG I; for (I = 0u; I < N; I++) C[I] = (GLfloat)V[I]; \
      Ps4OglSetCurrentTexCoord(C[0], C[1], C[2], C[3]); } }
PS4OGL_DEFINE_TEXCOORD1(TexCoord1d, GLdouble)
PS4OGL_DEFINE_TEXCOORDV(1, TexCoord1dv, GLdouble)
PS4OGL_DEFINE_TEXCOORD1(TexCoord1f, GLfloat)
PS4OGL_DEFINE_TEXCOORDV(1, TexCoord1fv, GLfloat)
PS4OGL_DEFINE_TEXCOORD1(TexCoord1i, GLint)
PS4OGL_DEFINE_TEXCOORDV(1, TexCoord1iv, GLint)
PS4OGL_DEFINE_TEXCOORD1(TexCoord1s, GLshort)
PS4OGL_DEFINE_TEXCOORDV(1, TexCoord1sv, GLshort)
PS4OGL_DEFINE_TEXCOORD2(2, TexCoord2d, GLdouble)
PS4OGL_DEFINE_TEXCOORDV(2, TexCoord2dv, GLdouble)
PS4OGL_DEFINE_TEXCOORD2(2, TexCoord2f, GLfloat)
PS4OGL_DEFINE_TEXCOORDV(2, TexCoord2fv, GLfloat)
PS4OGL_DEFINE_TEXCOORD2(2, TexCoord2i, GLint)
PS4OGL_DEFINE_TEXCOORDV(2, TexCoord2iv, GLint)
PS4OGL_DEFINE_TEXCOORD2(2, TexCoord2s, GLshort)
PS4OGL_DEFINE_TEXCOORDV(2, TexCoord2sv, GLshort)
PS4OGL_DEFINE_TEXCOORD3(TexCoord3d, GLdouble)
PS4OGL_DEFINE_TEXCOORDV(3, TexCoord3dv, GLdouble)
PS4OGL_DEFINE_TEXCOORD3(TexCoord3f, GLfloat)
PS4OGL_DEFINE_TEXCOORDV(3, TexCoord3fv, GLfloat)
PS4OGL_DEFINE_TEXCOORD3(TexCoord3i, GLint)
PS4OGL_DEFINE_TEXCOORDV(3, TexCoord3iv, GLint)
PS4OGL_DEFINE_TEXCOORD3(TexCoord3s, GLshort)
PS4OGL_DEFINE_TEXCOORDV(3, TexCoord3sv, GLshort)
PS4OGL_DEFINE_TEXCOORD4(TexCoord4d, GLdouble)
PS4OGL_DEFINE_TEXCOORDV(4, TexCoord4dv, GLdouble)
PS4OGL_DEFINE_TEXCOORD4(TexCoord4f, GLfloat)
PS4OGL_DEFINE_TEXCOORDV(4, TexCoord4fv, GLfloat)
PS4OGL_DEFINE_TEXCOORD4(TexCoord4i, GLint)
PS4OGL_DEFINE_TEXCOORDV(4, TexCoord4iv, GLint)
PS4OGL_DEFINE_TEXCOORD4(TexCoord4s, GLshort)
PS4OGL_DEFINE_TEXCOORDV(4, TexCoord4sv, GLshort)
#undef PS4OGL_DEFINE_TEXCOORDV
#undef PS4OGL_DEFINE_TEXCOORD4
#undef PS4OGL_DEFINE_TEXCOORD3
#undef PS4OGL_DEFINE_TEXCOORD2
#undef PS4OGL_DEFINE_TEXCOORD1

static BOOL
Ps4OglEnsureImmediateCapacity(PPS4OGL_NATIVE_STATE State, ULONG Needed)
{
    ULONG NewCapacity;
    PS4GPU_VERTEX *Vertices;
    if (Needed <= State->ImmediateVertexCapacity)
        return TRUE;
    NewCapacity = State->ImmediateVertexCapacity == 0 ? 64u : State->ImmediateVertexCapacity;
    while (NewCapacity < Needed)
        NewCapacity *= 2u;
    Vertices = State->ImmediateVertices == NULL
        ? (PS4GPU_VERTEX *)HeapAlloc(GetProcessHeap(), 0, NewCapacity * sizeof(PS4GPU_VERTEX))
        : (PS4GPU_VERTEX *)HeapReAlloc(GetProcessHeap(), 0, State->ImmediateVertices,
                                      NewCapacity * sizeof(PS4GPU_VERTEX));
    if (Vertices == NULL)
    {
        Ps4OglNativeSetError(State, GL_OUT_OF_MEMORY, "immediate vertex");
        return FALSE;
    }
    State->ImmediateVertices = Vertices;
    State->ImmediateVertexCapacity = NewCapacity;
    return TRUE;
}

static void
Ps4OglSubmitImmediateVertex(GLfloat X, GLfloat Y, GLfloat Z, GLfloat W)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    GLfloat Mvp[16], Position[4] = {X, Y, Z, W}, Clip[4], Tex[4];
    PS4GPU_VERTEX *Dst;
    if (State == NULL)
        return;
    if (!State->InsideBeginEnd)
    {
        Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glVertex");
        return;
    }
    if (!Ps4OglEnsureImmediateCapacity(State, State->ImmediateVertexCount + 1u))
        return;
    Ps4OglMulMat4Mat4(State->ProjectionMatrix, State->ModelViewMatrix, Mvp);
    Ps4OglMulMat4Vec4(Mvp, Position, Clip);
    Ps4OglMulMat4Vec4(State->TextureMatrix, State->Current.TexCoord, Tex);
    Dst = &State->ImmediateVertices[State->ImmediateVertexCount++];
    Dst->X = Clip[0]; Dst->Y = Clip[1]; Dst->Z = Clip[2]; Dst->W = Clip[3];
    Dst->R = State->Current.Color[0];
    Dst->G = State->Current.Color[1];
    Dst->B = State->Current.Color[2];
    Dst->A = State->Current.Color[3];
    Dst->U = Tex[0]; Dst->V = Tex[1];
    Dst->Pad0 = Dst->Pad1 = 0;
}

#define PS4OGL_DEFINE_VERTEX2(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(Type X, Type Y) \
    { Ps4OglSubmitImmediateVertex((GLfloat)X, (GLfloat)Y, 0.0f, 1.0f); }
#define PS4OGL_DEFINE_VERTEX2V(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(const Type *V) \
    { if (V != NULL) Ps4OglSubmitImmediateVertex((GLfloat)V[0], (GLfloat)V[1], 0.0f, 1.0f); }
#define PS4OGL_DEFINE_VERTEX3(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(Type X, Type Y, Type Z) \
    { Ps4OglSubmitImmediateVertex((GLfloat)X, (GLfloat)Y, (GLfloat)Z, 1.0f); }
#define PS4OGL_DEFINE_VERTEX3V(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(const Type *V) \
    { if (V != NULL) Ps4OglSubmitImmediateVertex((GLfloat)V[0], (GLfloat)V[1], (GLfloat)V[2], 1.0f); }
#define PS4OGL_DEFINE_VERTEX4(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(Type X, Type Y, Type Z, Type W) \
    { Ps4OglSubmitImmediateVertex((GLfloat)X, (GLfloat)Y, (GLfloat)Z, (GLfloat)W); }
#define PS4OGL_DEFINE_VERTEX4V(Name, Type) \
    static void APIENTRY Ps4OglApi##Name(const Type *V) \
    { if (V != NULL) Ps4OglSubmitImmediateVertex((GLfloat)V[0], (GLfloat)V[1], (GLfloat)V[2], (GLfloat)V[3]); }
PS4OGL_DEFINE_VERTEX2(Vertex2d, GLdouble) PS4OGL_DEFINE_VERTEX2V(Vertex2dv, GLdouble)
PS4OGL_DEFINE_VERTEX2(Vertex2f, GLfloat) PS4OGL_DEFINE_VERTEX2V(Vertex2fv, GLfloat)
PS4OGL_DEFINE_VERTEX2(Vertex2i, GLint) PS4OGL_DEFINE_VERTEX2V(Vertex2iv, GLint)
PS4OGL_DEFINE_VERTEX2(Vertex2s, GLshort) PS4OGL_DEFINE_VERTEX2V(Vertex2sv, GLshort)
PS4OGL_DEFINE_VERTEX3(Vertex3d, GLdouble) PS4OGL_DEFINE_VERTEX3V(Vertex3dv, GLdouble)
PS4OGL_DEFINE_VERTEX3(Vertex3f, GLfloat) PS4OGL_DEFINE_VERTEX3V(Vertex3fv, GLfloat)
PS4OGL_DEFINE_VERTEX3(Vertex3i, GLint) PS4OGL_DEFINE_VERTEX3V(Vertex3iv, GLint)
PS4OGL_DEFINE_VERTEX3(Vertex3s, GLshort) PS4OGL_DEFINE_VERTEX3V(Vertex3sv, GLshort)
PS4OGL_DEFINE_VERTEX4(Vertex4d, GLdouble) PS4OGL_DEFINE_VERTEX4V(Vertex4dv, GLdouble)
PS4OGL_DEFINE_VERTEX4(Vertex4f, GLfloat) PS4OGL_DEFINE_VERTEX4V(Vertex4fv, GLfloat)
PS4OGL_DEFINE_VERTEX4(Vertex4i, GLint) PS4OGL_DEFINE_VERTEX4V(Vertex4iv, GLint)
PS4OGL_DEFINE_VERTEX4(Vertex4s, GLshort) PS4OGL_DEFINE_VERTEX4V(Vertex4sv, GLshort)
#undef PS4OGL_DEFINE_VERTEX4V
#undef PS4OGL_DEFINE_VERTEX4
#undef PS4OGL_DEFINE_VERTEX3V
#undef PS4OGL_DEFINE_VERTEX3
#undef PS4OGL_DEFINE_VERTEX2V
#undef PS4OGL_DEFINE_VERTEX2

static void APIENTRY
Ps4OglApiBegin(GLenum Mode)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL)
        return;
    if (Context->Native.InsideBeginEnd)
    {
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glBegin");
        return;
    }
    switch (Mode)
    {
        case GL_POINTS: case GL_LINES: case GL_LINE_STRIP: case GL_LINE_LOOP:
        case GL_TRIANGLES: case GL_TRIANGLE_STRIP: case GL_TRIANGLE_FAN:
        case GL_QUADS: case GL_QUAD_STRIP: case GL_POLYGON:
            break;
        default:
            Ps4OglNativeSetError(&Context->Native, GL_INVALID_ENUM, "glBegin");
            return;
    }
    Context->Native.InsideBeginEnd = TRUE;
    Context->Native.BeginMode = Mode;
    Context->Native.ImmediateVertexCount = 0;
}

static BOOL
Ps4OglSubmitImmediateTriangles(PPS4OGL_CONTEXT Context)
{
    PPS4OGL_NATIVE_STATE State = &Context->Native;
    ULONG OutCount = 0u, I;
    BOOL UseHw;
    BOOL Textured = State->Texture.Enabled != GL_FALSE;
    PS4OGL_GL3_BLEND_DESC BlendDesc;
    ULONG DesiredFlags = 0u;
    PPS4GPU_VERTEX Out;

    if (State->Texture.Enabled && State->Texture.Target != GL_TEXTURE_2D)
    {
        Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glEnd");
        return TRUE;
    }

    switch (State->BeginMode)
    {
        case GL_TRIANGLES:
            OutCount = (State->ImmediateVertexCount / 3u) * 3u;
            break;
        case GL_TRIANGLE_STRIP:
        case GL_TRIANGLE_FAN:
            OutCount = State->ImmediateVertexCount >= 3u
                ? (State->ImmediateVertexCount - 2u) * 3u : 0u;
            break;
        case GL_QUAD_STRIP:
            OutCount = State->ImmediateVertexCount >= 4u
                ? ((State->ImmediateVertexCount - 2u) / 2u) * 6u : 0u;
            break;
        case GL_QUADS:
            OutCount = (State->ImmediateVertexCount / 4u) * 6u;
            break;
        case GL_POLYGON:
            OutCount = State->ImmediateVertexCount >= 3u
                ? (State->ImmediateVertexCount - 2u) * 3u : 0u;
            break;
        default:
            break;
    }
    if (OutCount < 3u)
        return TRUE;

    UseHw = Context->HasHwGfx3d &&
            Ps4OglGetHwDrawFlags(State, FALSE, &DesiredFlags);
    if (Textured && !UseHw)
    {
        Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glEnd");
        return TRUE;
    }
    if (Textured)
    {
        Ps4OglFlushHwBatch(Context, FALSE);
        if (!Ps4OglEnsureHwVertCapacity(Context, OutCount))
            return FALSE;
        Out = Context->HwVerts;
    }
    else
    {
        Out = Ps4OglBeginHwDrawVertices(Context, OutCount, DesiredFlags, NULL, UseHw, NULL);
        if (Out == NULL)
        {
            Ps4OglNativeSetError(State, GL_OUT_OF_MEMORY, "glEnd");
            return FALSE;
        }
    }
    I = 0u;
    switch (State->BeginMode)
    {
        case GL_TRIANGLES:
            CopyMemory(Out, State->ImmediateVertices, OutCount * sizeof(PS4GPU_VERTEX));
            break;
        case GL_TRIANGLE_STRIP:
            for (ULONG T = 0u; T < State->ImmediateVertexCount - 2u; T++)
            {
                Out[I++] = State->ImmediateVertices[T];
                Out[I++] = State->ImmediateVertices[T + ((T & 1u) ? 2u : 1u)];
                Out[I++] = State->ImmediateVertices[T + ((T & 1u) ? 1u : 2u)];
            }
            break;
        case GL_TRIANGLE_FAN:
        case GL_POLYGON:
            for (ULONG T = 1u; T + 1u < State->ImmediateVertexCount; T++)
            {
                Out[I++] = State->ImmediateVertices[0];
                Out[I++] = State->ImmediateVertices[T];
                Out[I++] = State->ImmediateVertices[T + 1u];
            }
            break;
        case GL_QUADS:
            for (ULONG Q = 0u; Q + 3u < State->ImmediateVertexCount; Q += 4u)
            {
                Out[I++] = State->ImmediateVertices[Q];
                Out[I++] = State->ImmediateVertices[Q + 1u];
                Out[I++] = State->ImmediateVertices[Q + 2u];
                Out[I++] = State->ImmediateVertices[Q];
                Out[I++] = State->ImmediateVertices[Q + 2u];
                Out[I++] = State->ImmediateVertices[Q + 3u];
            }
            break;
        case GL_QUAD_STRIP:
            for (ULONG Q = 0u; Q + 3u < State->ImmediateVertexCount; Q += 2u)
            {
                Out[I++] = State->ImmediateVertices[Q];
                Out[I++] = State->ImmediateVertices[Q + 1u];
                Out[I++] = State->ImmediateVertices[Q + 2u];
                Out[I++] = State->ImmediateVertices[Q + 1u];
                Out[I++] = State->ImmediateVertices[Q + 3u];
                Out[I++] = State->ImmediateVertices[Q + 2u];
            }
            break;
        default:
            break;
    }
    if (Textured)
    {
        BlendDesc.BlendEqRgb = State->Color.BlendEquationRgb;
        BlendDesc.BlendEqAlpha = State->Color.BlendEquationAlpha;
        BlendDesc.BlendSrcRgb = State->Color.BlendSrc;
        BlendDesc.BlendDstRgb = State->Color.BlendDst;
        BlendDesc.BlendSrcAlpha = State->Color.BlendSrcAlpha;
        BlendDesc.BlendDstAlpha = State->Color.BlendDstAlpha;
        CopyMemory(BlendDesc.BlendColor, State->Color.BlendColor,
                   sizeof(BlendDesc.BlendColor));
        BOOL Submitted = Ps4OglSubmitBuiltinTexDraw(
            PS4_3D_TOPO_TRILIST,
            NULL,
            Ps4OglFboGetActiveTextureUnit(Context->FboState),
            Out,
            OutCount,
            &BlendDesc);
        if (!Submitted)
            Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glEnd");
        return TRUE;
    }
    return Ps4OglCommitHwDrawVertices(Context, OutCount);
}

static BOOL
Ps4OglProjectImmediate(
    PPS4OGL_CONTEXT Context,
    const PS4GPU_VERTEX *Vertex,
    GLint *OutX,
    GLint *OutY,
    GLfloat *OutDepth)
{
    PS4GPU_VERTEX Clip = *Vertex;
    GLfloat InvW, X, Y, Z;
    Ps4OglApplyViewportToClip(Context, &Clip);
    if (Clip.W <= 1e-6f)
        return FALSE;
    InvW = 1.0f / Clip.W;
    X = ((Clip.X * InvW) * 0.5f + 0.5f) * (GLfloat)Context->Width;
    Y = ((Clip.Y * InvW) * 0.5f + 0.5f) * (GLfloat)Context->Height;
    Z = (Clip.Z * InvW) * 0.5f + 0.5f;
    *OutX = (GLint)floorf(X);
    *OutY = (GLint)floorf(Y);
    *OutDepth = Z;
    return TRUE;
}

static void
Ps4OglWriteImmediatePixel(
    PPS4OGL_CONTEXT Context,
    GLint X,
    GLint Y,
    GLfloat Depth,
    const PS4GPU_VERTEX *Vertex)
{
    PPS4OGL_NATIVE_STATE State = &Context->Native;
    ULONG WriteMask = Ps4OglGetColorWriteMask(State);
    ULONG Dst, Out;
    GLfloat R = Vertex->R, G = Vertex->G, B = Vertex->B, A = Vertex->A;
    GLuint DepthValue;

    if (X < 0 || Y < 0 || X >= (GLint)Context->Width || Y >= (GLint)Context->Height)
        return;
    if (State->Scissor.Enabled &&
        (X < State->Scissor.X || Y < State->Scissor.Y ||
         X >= State->Scissor.X + State->Scissor.Width ||
         Y >= State->Scissor.Y + State->Scissor.Height))
    {
        return;
    }
    if (State->Depth.Test)
    {
        if (!Ps4OglNativeEnsureDepthBuffer(State, Context->Width, Context->Height))
            return;
        Depth = Depth < 0.0f ? 0.0f : Depth > 1.0f ? 1.0f : Depth;
        DepthValue = (GLuint)(Depth * 4294967295.0f);
        if (!Ps4OglDepthTestPass(State->Depth.Func, DepthValue,
                State->Depth.Buffer[(SIZE_T)Y * Context->Width + X]))
            return;
        if (State->Depth.Mask)
            State->Depth.Buffer[(SIZE_T)Y * Context->Width + X] = DepthValue;
    }
    if (WriteMask == 0u)
        return;
    Dst = Context->BackBuffer[(SIZE_T)Y * Context->Width + X];
    if (State->Color.BlendEnabled)
    {
        GLfloat Dr = (GLfloat)((Dst >> 16) & 0xFFu) / 255.0f;
        GLfloat Dg = (GLfloat)((Dst >> 8) & 0xFFu) / 255.0f;
        GLfloat Db = (GLfloat)(Dst & 0xFFu) / 255.0f;
        GLfloat Da = (GLfloat)((Dst >> 24) & 0xFFu) / 255.0f;
        GLfloat Sfr, Sfg, Sfb, Sfa, Dfr, Dfg, Dfb, Dfa;
        GLfloat SrA[4], DrA[4];
        Ps4OglEvalBlendFactor(State->Color.BlendSrc, R, G, B, A, Dr, Dg, Db, Da,
                              State->Color.BlendColor,
                              &Sfr, &Sfg, &Sfb, &Sfa);
        Ps4OglEvalBlendFactor(State->Color.BlendDst, R, G, B, A, Dr, Dg, Db, Da,
                              State->Color.BlendColor,
                              &Dfr, &Dfg, &Dfb, &Dfa);
        Ps4OglEvalBlendFactor(State->Color.BlendSrcAlpha,
                              R, G, B, A, Dr, Dg, Db, Da, State->Color.BlendColor,
                              &SrA[0], &SrA[1], &SrA[2], &Sfa);
        Ps4OglEvalBlendFactor(State->Color.BlendDstAlpha,
                              R, G, B, A, Dr, Dg, Db, Da, State->Color.BlendColor,
                              &DrA[0], &DrA[1], &DrA[2], &Dfa);
        R = Ps4OglBlendChannel(State->Color.BlendEquationRgb, R, Dr, Sfr, Dfr);
        G = Ps4OglBlendChannel(State->Color.BlendEquationRgb, G, Dg, Sfg, Dfg);
        B = Ps4OglBlendChannel(State->Color.BlendEquationRgb, B, Db, Sfb, Dfb);
        A = Ps4OglBlendChannel(State->Color.BlendEquationAlpha, A, Da, Sfa, Dfa);
    }
    Out = Ps4OglPackArgb(Ps4OglFloatToByte(R), Ps4OglFloatToByte(G),
                         Ps4OglFloatToByte(B), Ps4OglFloatToByte(A));
    Context->BackBuffer[(SIZE_T)Y * Context->Width + X] =
        (Dst & ~WriteMask) | (Out & WriteMask);
    Context->SwDirty = TRUE;
}

static void
Ps4OglRasterImmediateSegment(
    PPS4OGL_CONTEXT Context,
    const PS4GPU_VERTEX *A,
    const PS4GPU_VERTEX *B)
{
    GLint X0, Y0, X1, Y1, Dx, Dy, Sx, Sy, Err, E2;
    GLfloat Z0, Z1, OriginalDx, OriginalDy, Steps = 0.0f, Step = 0.0f;
    if (!Ps4OglProjectImmediate(Context, A, &X0, &Y0, &Z0) ||
        !Ps4OglProjectImmediate(Context, B, &X1, &Y1, &Z1))
        return;
    Dx = abs(X1 - X0);
    Dy = -abs(Y1 - Y0);
    Sx = X0 < X1 ? 1 : -1;
    Sy = Y0 < Y1 ? 1 : -1;
    Err = Dx + Dy;
    OriginalDx = (GLfloat)Dx;
    OriginalDy = (GLfloat)-Dy;
    for (;;)
    {
        GLfloat T = Step / max(1.0f, max(OriginalDx, OriginalDy));
        Ps4OglWriteImmediatePixel(Context, X0, Y0, Z0 + (Z1 - Z0) * T, B);
        if (X0 == X1 && Y0 == Y1)
            break;
        E2 = 2 * Err;
        if (E2 >= Dy) { Err += Dy; X0 += Sx; Steps++; }
        if (E2 <= Dx) { Err += Dx; Y0 += Sy; Steps++; }
        Step = max(Step, Steps / 2.0f);
    }
}

static BOOL
Ps4OglSubmitImmediatePointsAndLines(PPS4OGL_CONTEXT Context)
{
    PPS4OGL_NATIVE_STATE State = &Context->Native;
    ULONG Count = State->ImmediateVertexCount;
    ULONG I;

    if (!Ps4OglSatisfyQueuedSync(Context))
        return FALSE;
    if (State->Texture.Enabled)
    {
        ULONG SubmitCount = Count + (State->BeginMode == GL_LINE_LOOP && Count > 1u ? 1u : 0u);
        ULONG Topology = State->BeginMode == GL_POINTS ? PS4_3D_TOPO_POINTLIST :
                         State->BeginMode == GL_LINES ? PS4_3D_TOPO_LINELIST :
                                                       PS4_3D_TOPO_LINESTRIP;
        PS4OGL_GL3_BLEND_DESC BlendDesc;
        BOOL Submitted;

        if (!Context->HasHwGfx3d)
        {
            Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glEnd");
            return TRUE;
        }
        if (SubmitCount == 0u)
            return TRUE;
        if (!Ps4OglEnsureImmediateCapacity(State, SubmitCount))
            return FALSE;
        if (State->BeginMode == GL_LINE_LOOP && Count > 1u)
            State->ImmediateVertices[Count] = State->ImmediateVertices[0];
        BlendDesc.BlendEqRgb = State->Color.BlendEquationRgb;
        BlendDesc.BlendEqAlpha = State->Color.BlendEquationAlpha;
        BlendDesc.BlendSrcRgb = State->Color.BlendSrc;
        BlendDesc.BlendDstRgb = State->Color.BlendDst;
        BlendDesc.BlendSrcAlpha = State->Color.BlendSrcAlpha;
        BlendDesc.BlendDstAlpha = State->Color.BlendDstAlpha;
        CopyMemory(BlendDesc.BlendColor, State->Color.BlendColor,
                   sizeof(BlendDesc.BlendColor));
        Ps4OglFlushHwBatch(Context, FALSE);
        Submitted = Ps4OglSubmitBuiltinTexDraw(
            Topology,
            NULL,
            Ps4OglFboGetActiveTextureUnit(Context->FboState),
            State->ImmediateVertices,
            SubmitCount,
            &BlendDesc);
        if (!Submitted)
            Ps4OglNativeSetError(State, GL_INVALID_OPERATION, "glEnd");
        return TRUE;
    }
    Ps4OglSyncHwToBackBuffer(Context);
    if (State->BeginMode == GL_POINTS)
    {
        for (I = 0u; I < Count; I++)
        {
            GLint X, Y, Dx, Dy;
            GLfloat Depth;
            GLint Radius = max(0, (GLint)(State->Polygon.PointSize * 0.5f));
            if (!Ps4OglProjectImmediate(Context, &State->ImmediateVertices[I], &X, &Y, &Depth))
                continue;
            for (Dy = -Radius; Dy <= Radius; Dy++)
                for (Dx = -Radius; Dx <= Radius; Dx++)
                    Ps4OglWriteImmediatePixel(Context, X + Dx, Y + Dy, Depth,
                                              &State->ImmediateVertices[I]);
        }
        return TRUE;
    }

    if (State->BeginMode == GL_LINES)
    {
        for (I = 0u; I + 1u < Count; I += 2u)
            Ps4OglRasterImmediateSegment(Context, &State->ImmediateVertices[I],
                                         &State->ImmediateVertices[I + 1u]);
        return TRUE;
    }
    for (I = 1u; I < Count; I++)
    {
        Ps4OglRasterImmediateSegment(Context, &State->ImmediateVertices[I - 1u],
                                     &State->ImmediateVertices[I]);
    }
    if (State->BeginMode == GL_LINE_LOOP && Count > 1u)
        Ps4OglRasterImmediateSegment(Context, &State->ImmediateVertices[Count - 1u],
                                     &State->ImmediateVertices[0]);
    return TRUE;
}

static void APIENTRY
Ps4OglApiEnd(void)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL)
        return;
    if (!Context->Native.InsideBeginEnd)
    {
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glEnd");
        return;
    }
    Context->Native.InsideBeginEnd = FALSE;
    if (Context->Native.BeginMode == GL_POINTS || Context->Native.BeginMode == GL_LINES ||
        Context->Native.BeginMode == GL_LINE_STRIP || Context->Native.BeginMode == GL_LINE_LOOP)
    {
        Ps4OglSubmitImmediatePointsAndLines(Context);
        return;
    }
    Ps4OglSubmitImmediateTriangles(Context);
}

static void
Ps4OglRectImpl(GLdouble X1, GLdouble Y1, GLdouble X2, GLdouble Y2)
{
    Ps4OglApiBegin(GL_QUADS);
    Ps4OglSubmitImmediateVertex((GLfloat)X1, (GLfloat)Y1, 0.0f, 1.0f);
    Ps4OglSubmitImmediateVertex((GLfloat)X2, (GLfloat)Y1, 0.0f, 1.0f);
    Ps4OglSubmitImmediateVertex((GLfloat)X2, (GLfloat)Y2, 0.0f, 1.0f);
    Ps4OglSubmitImmediateVertex((GLfloat)X1, (GLfloat)Y2, 0.0f, 1.0f);
    Ps4OglApiEnd();
}

static void APIENTRY Ps4OglApiRectd(GLdouble X1, GLdouble Y1, GLdouble X2, GLdouble Y2)
{ Ps4OglRectImpl(X1, Y1, X2, Y2); }
static void APIENTRY Ps4OglApiRectdv(const GLdouble *V1, const GLdouble *V2)
{ if (V1 != NULL && V2 != NULL) Ps4OglRectImpl(V1[0], V1[1], V2[0], V2[1]); }
static void APIENTRY Ps4OglApiRectf(GLfloat X1, GLfloat Y1, GLfloat X2, GLfloat Y2)
{ Ps4OglRectImpl(X1, Y1, X2, Y2); }
static void APIENTRY Ps4OglApiRectfv(const GLfloat *V1, const GLfloat *V2)
{ if (V1 != NULL && V2 != NULL) Ps4OglRectImpl(V1[0], V1[1], V2[0], V2[1]); }
static void APIENTRY Ps4OglApiRecti(GLint X1, GLint Y1, GLint X2, GLint Y2)
{ Ps4OglRectImpl(X1, Y1, X2, Y2); }
static void APIENTRY Ps4OglApiRectiv(const GLint *V1, const GLint *V2)
{ if (V1 != NULL && V2 != NULL) Ps4OglRectImpl(V1[0], V1[1], V2[0], V2[1]); }
static void APIENTRY Ps4OglApiRects(GLshort X1, GLshort Y1, GLshort X2, GLshort Y2)
{ Ps4OglRectImpl(X1, Y1, X2, Y2); }
static void APIENTRY Ps4OglApiRectsv(const GLshort *V1, const GLshort *V2)
{ if (V1 != NULL && V2 != NULL) Ps4OglRectImpl(V1[0], V1[1], V2[0], V2[1]); }

static SIZE_T
Ps4OglNativeGlTypeSize(GLenum Type)
{
    switch (Type)
    {
        case GL_BYTE:
        case GL_UNSIGNED_BYTE: return 1u;
        case GL_SHORT:
        case GL_UNSIGNED_SHORT:
        case GL_2_BYTES:
        case GL_HALF_FLOAT: return 2u;
        case GL_INT:
        case GL_UNSIGNED_INT:
        case GL_FLOAT:
        case GL_4_BYTES: return 4u;
        case GL_DOUBLE: return 8u;
        case GL_3_BYTES: return 3u;
        default: return 0u;
    }
}

static BOOL
Ps4OglSetClientArray(
    PPS4OGL_NATIVE_CLIENT_ARRAY Array,
    GLint Size,
    GLenum Type,
    GLsizei Stride,
    const GLvoid *Pointer,
    LPCSTR Where)
{
    PPS4OGL_NATIVE_STATE State;
    SIZE_T TypeSize = Ps4OglNativeGlTypeSize(Type);
    struct _PS4OGL_GL3_BUFFER *NewBuffer = NULL;
    SIZE_T Offset = 0u;
    if (!Ps4OglCurrentCanChangeState(&State, Where))
        return FALSE;
    if (TypeSize == 0u || Size <= 0 || Size > 4 || Stride < 0)
    {
        Ps4OglNativeSetError(State, TypeSize == 0u ? GL_INVALID_ENUM : GL_INVALID_VALUE, Where);
        return FALSE;
    }
    if (!Ps4OglGl3CaptureClientArrayBuffer(Pointer, &NewBuffer, &Offset))
    {
        Ps4OglNativeSetError(State, GL_INVALID_OPERATION, Where);
        return FALSE;
    }
    UNREFERENCED_PARAMETER(Offset);
    Ps4OglGl3ReleaseTextureBuffer(Array->Buffer);
    Array->Buffer = NewBuffer;
    Array->Size = Size;
    Array->Type = Type;
    Array->StrideB = Stride != 0 ? Stride : (GLsizei)((SIZE_T)Size * TypeSize);
    Array->Pointer = Pointer;
    return TRUE;
}

static void APIENTRY
Ps4OglApiVertexPointer(GLint Size, GLenum Type, GLsizei Stride, const GLvoid *Pointer)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    if (State != NULL)
        Ps4OglSetClientArray(&State->Array.Vertex, Size, Type, Stride, Pointer, "glVertexPointer");
}

static void APIENTRY
Ps4OglApiNormalPointer(GLenum Type, GLsizei Stride, const GLvoid *Pointer)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    if (State != NULL)
        Ps4OglSetClientArray(&State->Array.Normal, 3, Type, Stride, Pointer, "glNormalPointer");
}

static void APIENTRY
Ps4OglApiColorPointer(GLint Size, GLenum Type, GLsizei Stride, const GLvoid *Pointer)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    if (State != NULL)
        Ps4OglSetClientArray(&State->Array.Color, Size, Type, Stride, Pointer, "glColorPointer");
}

static void APIENTRY
Ps4OglApiTexCoordPointer(GLint Size, GLenum Type, GLsizei Stride, const GLvoid *Pointer)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    if (State != NULL)
        Ps4OglSetClientArray(&State->Array.TexCoord, Size, Type, Stride, Pointer, "glTexCoordPointer");
}

static void APIENTRY
Ps4OglApiInterleavedArrays(GLenum Format, GLsizei Stride, const GLvoid *Pointer)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    ULONG Size = 0u, VOffset = 0u, VSize = 0u, VType = GL_FLOAT;
    ULONG NOffset = 0u, COffset = 0u, CSize = 0u, CType = 0u, TOffset = 0u, TSize = 0u;

    if (State == NULL)
        return;
    if (Stride < 0)
    {
        Ps4OglNativeSetError(State, GL_INVALID_VALUE, "glInterleavedArrays");
        return;
    }
    switch (Format)
    {
        case GL_V2F: Size = 8u; VSize = 2u; break;
        case GL_V3F: Size = 12u; VSize = 3u; break;
        case GL_C4UB_V2F: Size = 12u; CSize = 4u; CType = GL_UNSIGNED_BYTE; VOffset = 4u; VSize = 2u; break;
        case GL_C4UB_V3F: Size = 16u; CSize = 4u; CType = GL_UNSIGNED_BYTE; VOffset = 4u; VSize = 3u; break;
        case GL_C3F_V3F: Size = 24u; CSize = 3u; CType = GL_FLOAT; VOffset = 12u; VSize = 3u; break;
        case GL_N3F_V3F: Size = 24u; NOffset = 0u; VOffset = 12u; VSize = 3u; break;
        case GL_C4F_N3F_V3F: Size = 40u; CSize = 4u; CType = GL_FLOAT; NOffset = 16u; VOffset = 28u; VSize = 3u; break;
        case GL_T2F_V3F: Size = 20u; TSize = 2u; VOffset = 8u; VSize = 3u; break;
        case GL_T4F_V4F: Size = 32u; TSize = 4u; VOffset = 16u; VSize = 4u; break;
        case GL_T2F_C4UB_V3F: Size = 24u; TSize = 2u; COffset = 8u; CSize = 4u; CType = GL_UNSIGNED_BYTE; VOffset = 12u; VSize = 3u; break;
        case GL_T2F_C3F_V3F: Size = 32u; TSize = 2u; COffset = 8u; CSize = 3u; CType = GL_FLOAT; VOffset = 20u; VSize = 3u; break;
        case GL_T2F_N3F_V3F: Size = 32u; TSize = 2u; NOffset = 8u; VOffset = 20u; VSize = 3u; break;
        case GL_T2F_C4F_N3F_V3F: Size = 48u; TSize = 2u; COffset = 8u; CSize = 4u; CType = GL_FLOAT; NOffset = 24u; VOffset = 36u; VSize = 3u; break;
        case GL_T4F_C4F_N3F_V4F: Size = 60u; TSize = 4u; COffset = 16u; CSize = 4u; CType = GL_FLOAT; NOffset = 32u; VOffset = 44u; VSize = 4u; break;
        default:
            Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glInterleavedArrays");
            return;
    }
    if (Stride == 0)
        Stride = (GLsizei)Size;
    if (!Ps4OglSetClientArray(
            &State->Array.Vertex, VSize, VType, Stride,
            (const GLvoid *)((UINT_PTR)Pointer + VOffset), "glInterleavedArrays"))
        return;
    State->Array.Vertex.Enabled = GL_TRUE;
    State->Array.Normal.Enabled = GL_FALSE;
    State->Array.Color.Enabled = GL_FALSE;
    State->Array.TexCoord.Enabled = GL_FALSE;
    if (Format == GL_N3F_V3F || Format == GL_C4F_N3F_V3F ||
        Format == GL_T2F_N3F_V3F || Format == GL_T2F_C4F_N3F_V3F ||
        Format == GL_T4F_C4F_N3F_V4F)
    {
        if (!Ps4OglSetClientArray(
                &State->Array.Normal, 3, GL_FLOAT, Stride,
                (const GLvoid *)((UINT_PTR)Pointer + NOffset), "glInterleavedArrays"))
            return;
        State->Array.Normal.Enabled = GL_TRUE;
    }
    if (CSize != 0u)
    {
        if (!Ps4OglSetClientArray(
                &State->Array.Color, CSize, CType, Stride,
                (const GLvoid *)((UINT_PTR)Pointer + COffset), "glInterleavedArrays"))
            return;
        State->Array.Color.Enabled = GL_TRUE;
    }
    if (TSize != 0u)
    {
        if (!Ps4OglSetClientArray(
                &State->Array.TexCoord, TSize, GL_FLOAT, Stride,
                (const GLvoid *)((UINT_PTR)Pointer + TOffset), "glInterleavedArrays"))
            return;
        State->Array.TexCoord.Enabled = GL_TRUE;
    }
}

static void
Ps4OglSetClientState(GLenum Array, BOOL Enable)
{
    PPS4OGL_NATIVE_STATE State;
    PS4OGL_NATIVE_CLIENT_ARRAY *ClientArray;
    if (!Ps4OglCurrentCanChangeState(&State, Enable ? "glEnableClientState" : "glDisableClientState"))
        return;
    switch (Array)
    {
        case GL_VERTEX_ARRAY: ClientArray = &State->Array.Vertex; break;
        case GL_NORMAL_ARRAY: ClientArray = &State->Array.Normal; break;
        case GL_COLOR_ARRAY: ClientArray = &State->Array.Color; break;
        case GL_TEXTURE_COORD_ARRAY: ClientArray = &State->Array.TexCoord; break;
        default:
            Ps4OglNativeSetError(State, GL_INVALID_ENUM,
                                 Enable ? "glEnableClientState" : "glDisableClientState");
            return;
    }
    ClientArray->Enabled = Enable ? GL_TRUE : GL_FALSE;
}

static void APIENTRY
Ps4OglApiEnableClientState(GLenum Array)
{
    Ps4OglSetClientState(Array, TRUE);
}

static void APIENTRY
Ps4OglApiDisableClientState(GLenum Array)
{
    Ps4OglSetClientState(Array, FALSE);
}

static void APIENTRY
Ps4OglApiArrayElement(GLint I)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    PS4GPU_VERTEX Vertex;
    GLfloat Mvp[16] = {0};
    if (Context == NULL || I < 0)
    {
        Ps4OglNativeSetError(Ps4OglGetCurrentNativeState(),
                             I < 0 ? GL_INVALID_VALUE : GL_INVALID_OPERATION,
                             "glArrayElement");
        return;
    }
    if (!Ps4OglReadGl1Vertex(&Context->Native, Mvp, TRUE, (ULONG)I, &Vertex))
    {
        Ps4OglNativeSetError(&Context->Native, GL_INVALID_OPERATION, "glArrayElement");
        return;
    }
    Ps4OglSetCurrentColor4(Vertex.R, Vertex.G, Vertex.B, Vertex.A);
    Ps4OglSubmitImmediateVertex(Vertex.X, Vertex.Y, Vertex.Z, Vertex.W);
}

static void APIENTRY
Ps4OglApiGetPointerv(GLenum Pname, GLvoid **Params)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    if (State == NULL || Params == NULL)
        return;
    switch (Pname)
    {
        case GL_VERTEX_ARRAY_POINTER: *Params = (GLvoid *)State->Array.Vertex.Pointer; return;
        case GL_NORMAL_ARRAY_POINTER: *Params = (GLvoid *)State->Array.Normal.Pointer; return;
        case GL_COLOR_ARRAY_POINTER: *Params = (GLvoid *)State->Array.Color.Pointer; return;
        case GL_TEXTURE_COORD_ARRAY_POINTER: *Params = (GLvoid *)State->Array.TexCoord.Pointer; return;
        default:
            Ps4OglNativeSetError(State, GL_INVALID_ENUM, "glGetPointerv");
            return;
    }
}

static GLenum APIENTRY
Ps4OglApiGetError(void)
{
    PPS4OGL_NATIVE_STATE State = Ps4OglGetCurrentNativeState();
    GLenum Error;
    if (State == NULL)
        return GL_NO_ERROR;
    Error = State->Error;
    State->Error = GL_NO_ERROR;
    return Error;
}

#define USE_GL_FUNC(Name, Args, CallArgs, Offset, Stack) \
    static void APIENTRY Ps4OglCoreReject##Name Args \
    { Ps4OglRejectRemovedCoreCommand("gl" #Name); }
#define USE_GL_FUNC_RET(Name, Result, Args, CallArgs, Offset, Stack) \
    static Result APIENTRY Ps4OglCoreReject##Name Args \
    { Ps4OglRejectRemovedCoreCommand("gl" #Name); return (Result)0; }
#include "glfuncs.h"
#undef USE_GL_FUNC
#undef USE_GL_FUNC_RET

static BOOL
Ps4OglRetainsCoreIcdEntry(ULONG Entry)
{
    /* OpenGL-Registry gl.xml: GL 1.1 ICD entries still present in 3.2 core. */
    switch (Entry)
    {
        case 152: case 157: case 158: case 168: case 173: case 174: case 176:
        case 178: case 179: case 180: case 181: case 182: case 183:
        case 202: case 203: case 206: case 207: case 208: case 209: case 210: case 211:
        case 214: case 215: case 216: case 217:
        case 241: case 242: case 243: case 244: case 245: case 249: case 250:
        case 254: case 256: case 258: case 260: case 261: case 262: case 263: case 275:
        case 281: case 282: case 283: case 284: case 285: case 286: case 288:
        case 305: case 307: case 310: case 311: case 319:
        case 323: case 324: case 325: case 326: case 327: case 328: case 330: case 332: case 333:
            return TRUE;
        default:
            return FALSE;
    }
}

static void
Ps4OglInitializeProcTable(VOID)
{
    Ps4OglProcTable.EntryCount = PS4OGL_ICD_ENTRY_COUNT;
    CopyMemory(Ps4OglProcTable.Entries,
               Ps4OglNativeDispatchEntries,
               sizeof(Ps4OglNativeDispatchEntries));

    Ps4OglProcTable.Entries[7]   = (PROC)Ps4OglApiBegin;
    Ps4OglProcTable.Entries[9]   = (PROC)Ps4OglApiColor3b;
    Ps4OglProcTable.Entries[10]  = (PROC)Ps4OglApiColor3bv;
    Ps4OglProcTable.Entries[11]  = (PROC)Ps4OglApiColor3d;
    Ps4OglProcTable.Entries[12]  = (PROC)Ps4OglApiColor3dv;
    Ps4OglProcTable.Entries[13]  = (PROC)Ps4OglApiColor3f;
    Ps4OglProcTable.Entries[14]  = (PROC)Ps4OglApiColor3fv;
    Ps4OglProcTable.Entries[15]  = (PROC)Ps4OglApiColor3i;
    Ps4OglProcTable.Entries[16]  = (PROC)Ps4OglApiColor3iv;
    Ps4OglProcTable.Entries[17]  = (PROC)Ps4OglApiColor3s;
    Ps4OglProcTable.Entries[18]  = (PROC)Ps4OglApiColor3sv;
    Ps4OglProcTable.Entries[19]  = (PROC)Ps4OglApiColor3ub;
    Ps4OglProcTable.Entries[20]  = (PROC)Ps4OglApiColor3ubv;
    Ps4OglProcTable.Entries[21]  = (PROC)Ps4OglApiColor3ui;
    Ps4OglProcTable.Entries[22]  = (PROC)Ps4OglApiColor3uiv;
    Ps4OglProcTable.Entries[23]  = (PROC)Ps4OglApiColor3us;
    Ps4OglProcTable.Entries[24]  = (PROC)Ps4OglApiColor3usv;
    Ps4OglProcTable.Entries[25]  = (PROC)Ps4OglApiColor4b;
    Ps4OglProcTable.Entries[26]  = (PROC)Ps4OglApiColor4bv;
    Ps4OglProcTable.Entries[27]  = (PROC)Ps4OglApiColor4d;
    Ps4OglProcTable.Entries[28]  = (PROC)Ps4OglApiColor4dv;
    Ps4OglProcTable.Entries[29]  = (PROC)Ps4OglApiColor4f;
    Ps4OglProcTable.Entries[30]  = (PROC)Ps4OglApiColor4fv;
    Ps4OglProcTable.Entries[31]  = (PROC)Ps4OglApiColor4i;
    Ps4OglProcTable.Entries[32]  = (PROC)Ps4OglApiColor4iv;
    Ps4OglProcTable.Entries[33]  = (PROC)Ps4OglApiColor4s;
    Ps4OglProcTable.Entries[34]  = (PROC)Ps4OglApiColor4sv;
    Ps4OglProcTable.Entries[35]  = (PROC)Ps4OglApiColor4ub;
    Ps4OglProcTable.Entries[36]  = (PROC)Ps4OglApiColor4ubv;
    Ps4OglProcTable.Entries[37]  = (PROC)Ps4OglApiColor4ui;
    Ps4OglProcTable.Entries[38]  = (PROC)Ps4OglApiColor4uiv;
    Ps4OglProcTable.Entries[39]  = (PROC)Ps4OglApiColor4us;
    Ps4OglProcTable.Entries[40]  = (PROC)Ps4OglApiColor4usv;
    Ps4OglProcTable.Entries[43]  = (PROC)Ps4OglApiEnd;
    Ps4OglProcTable.Entries[52]  = (PROC)Ps4OglApiNormal3b;
    Ps4OglProcTable.Entries[53]  = (PROC)Ps4OglApiNormal3bv;
    Ps4OglProcTable.Entries[54]  = (PROC)Ps4OglApiNormal3d;
    Ps4OglProcTable.Entries[55]  = (PROC)Ps4OglApiNormal3dv;
    Ps4OglProcTable.Entries[56]  = (PROC)Ps4OglApiNormal3f;
    Ps4OglProcTable.Entries[57]  = (PROC)Ps4OglApiNormal3fv;
    Ps4OglProcTable.Entries[58]  = (PROC)Ps4OglApiNormal3i;
    Ps4OglProcTable.Entries[59]  = (PROC)Ps4OglApiNormal3iv;
    Ps4OglProcTable.Entries[60]  = (PROC)Ps4OglApiNormal3s;
    Ps4OglProcTable.Entries[61]  = (PROC)Ps4OglApiNormal3sv;
    Ps4OglProcTable.Entries[86]  = (PROC)Ps4OglApiRectd;
    Ps4OglProcTable.Entries[87]  = (PROC)Ps4OglApiRectdv;
    Ps4OglProcTable.Entries[88]  = (PROC)Ps4OglApiRectf;
    Ps4OglProcTable.Entries[89]  = (PROC)Ps4OglApiRectfv;
    Ps4OglProcTable.Entries[90]  = (PROC)Ps4OglApiRecti;
    Ps4OglProcTable.Entries[91]  = (PROC)Ps4OglApiRectiv;
    Ps4OglProcTable.Entries[92]  = (PROC)Ps4OglApiRects;
    Ps4OglProcTable.Entries[93]  = (PROC)Ps4OglApiRectsv;
    Ps4OglProcTable.Entries[94]  = (PROC)Ps4OglApiTexCoord1d;
    Ps4OglProcTable.Entries[95]  = (PROC)Ps4OglApiTexCoord1dv;
    Ps4OglProcTable.Entries[96]  = (PROC)Ps4OglApiTexCoord1f;
    Ps4OglProcTable.Entries[97]  = (PROC)Ps4OglApiTexCoord1fv;
    Ps4OglProcTable.Entries[98]  = (PROC)Ps4OglApiTexCoord1i;
    Ps4OglProcTable.Entries[99]  = (PROC)Ps4OglApiTexCoord1iv;
    Ps4OglProcTable.Entries[100] = (PROC)Ps4OglApiTexCoord1s;
    Ps4OglProcTable.Entries[101] = (PROC)Ps4OglApiTexCoord1sv;
    Ps4OglProcTable.Entries[102] = (PROC)Ps4OglApiTexCoord2d;
    Ps4OglProcTable.Entries[103] = (PROC)Ps4OglApiTexCoord2dv;
    Ps4OglProcTable.Entries[104] = (PROC)Ps4OglApiTexCoord2f;
    Ps4OglProcTable.Entries[105] = (PROC)Ps4OglApiTexCoord2fv;
    Ps4OglProcTable.Entries[106] = (PROC)Ps4OglApiTexCoord2i;
    Ps4OglProcTable.Entries[107] = (PROC)Ps4OglApiTexCoord2iv;
    Ps4OglProcTable.Entries[108] = (PROC)Ps4OglApiTexCoord2s;
    Ps4OglProcTable.Entries[109] = (PROC)Ps4OglApiTexCoord2sv;
    Ps4OglProcTable.Entries[110] = (PROC)Ps4OglApiTexCoord3d;
    Ps4OglProcTable.Entries[111] = (PROC)Ps4OglApiTexCoord3dv;
    Ps4OglProcTable.Entries[112] = (PROC)Ps4OglApiTexCoord3f;
    Ps4OglProcTable.Entries[113] = (PROC)Ps4OglApiTexCoord3fv;
    Ps4OglProcTable.Entries[114] = (PROC)Ps4OglApiTexCoord3i;
    Ps4OglProcTable.Entries[115] = (PROC)Ps4OglApiTexCoord3iv;
    Ps4OglProcTable.Entries[116] = (PROC)Ps4OglApiTexCoord3s;
    Ps4OglProcTable.Entries[117] = (PROC)Ps4OglApiTexCoord3sv;
    Ps4OglProcTable.Entries[118] = (PROC)Ps4OglApiTexCoord4d;
    Ps4OglProcTable.Entries[119] = (PROC)Ps4OglApiTexCoord4dv;
    Ps4OglProcTable.Entries[120] = (PROC)Ps4OglApiTexCoord4f;
    Ps4OglProcTable.Entries[121] = (PROC)Ps4OglApiTexCoord4fv;
    Ps4OglProcTable.Entries[122] = (PROC)Ps4OglApiTexCoord4i;
    Ps4OglProcTable.Entries[123] = (PROC)Ps4OglApiTexCoord4iv;
    Ps4OglProcTable.Entries[124] = (PROC)Ps4OglApiTexCoord4s;
    Ps4OglProcTable.Entries[125] = (PROC)Ps4OglApiTexCoord4sv;
    Ps4OglProcTable.Entries[126] = (PROC)Ps4OglApiVertex2d;
    Ps4OglProcTable.Entries[127] = (PROC)Ps4OglApiVertex2dv;
    Ps4OglProcTable.Entries[128] = (PROC)Ps4OglApiVertex2f;
    Ps4OglProcTable.Entries[129] = (PROC)Ps4OglApiVertex2fv;
    Ps4OglProcTable.Entries[130] = (PROC)Ps4OglApiVertex2i;
    Ps4OglProcTable.Entries[131] = (PROC)Ps4OglApiVertex2iv;
    Ps4OglProcTable.Entries[132] = (PROC)Ps4OglApiVertex2s;
    Ps4OglProcTable.Entries[133] = (PROC)Ps4OglApiVertex2sv;
    Ps4OglProcTable.Entries[134] = (PROC)Ps4OglApiVertex3d;
    Ps4OglProcTable.Entries[135] = (PROC)Ps4OglApiVertex3dv;
    Ps4OglProcTable.Entries[136] = (PROC)Ps4OglApiVertex3f;
    Ps4OglProcTable.Entries[137] = (PROC)Ps4OglApiVertex3fv;
    Ps4OglProcTable.Entries[138] = (PROC)Ps4OglApiVertex3i;
    Ps4OglProcTable.Entries[139] = (PROC)Ps4OglApiVertex3iv;
    Ps4OglProcTable.Entries[140] = (PROC)Ps4OglApiVertex3s;
    Ps4OglProcTable.Entries[141] = (PROC)Ps4OglApiVertex3sv;
    Ps4OglProcTable.Entries[142] = (PROC)Ps4OglApiVertex4d;
    Ps4OglProcTable.Entries[143] = (PROC)Ps4OglApiVertex4dv;
    Ps4OglProcTable.Entries[144] = (PROC)Ps4OglApiVertex4f;
    Ps4OglProcTable.Entries[145] = (PROC)Ps4OglApiVertex4fv;
    Ps4OglProcTable.Entries[146] = (PROC)Ps4OglApiVertex4i;
    Ps4OglProcTable.Entries[147] = (PROC)Ps4OglApiVertex4iv;
    Ps4OglProcTable.Entries[148] = (PROC)Ps4OglApiVertex4s;
    Ps4OglProcTable.Entries[149] = (PROC)Ps4OglApiVertex4sv;
    Ps4OglProcTable.Entries[152] = (PROC)Ps4OglApiCullFace;
    Ps4OglProcTable.Entries[157] = (PROC)Ps4OglApiFrontFace;
    Ps4OglProcTable.Entries[168] = (PROC)Ps4OglApiLineWidth;
    Ps4OglProcTable.Entries[173] = (PROC)Ps4OglApiPointSize;
    Ps4OglProcTable.Entries[174] = (PROC)Ps4OglApiPolygonMode;
    Ps4OglProcTable.Entries[176] = (PROC)Ps4OglApiScissor;
    Ps4OglProcTable.Entries[177] = (PROC)Ps4OglApiShadeModel;
    Ps4OglProcTable.Entries[206] = (PROC)Ps4OglApiClearColor;
    Ps4OglProcTable.Entries[207] = (PROC)Ps4OglApiClearStencil;
    Ps4OglProcTable.Entries[208] = (PROC)Ps4OglApiClearDepth;
    Ps4OglProcTable.Entries[209] = (PROC)Ps4OglApiStencilMask;
    Ps4OglProcTable.Entries[211] = (PROC)Ps4OglApiDepthMask;
    Ps4OglProcTable.Entries[243] = (PROC)Ps4OglApiStencilFunc;
    Ps4OglProcTable.Entries[244] = (PROC)Ps4OglApiStencilOp;
    Ps4OglProcTable.Entries[245] = (PROC)Ps4OglApiDepthFunc;
    Ps4OglProcTable.Entries[261] = (PROC)Ps4OglApiGetError;
    Ps4OglProcTable.Entries[288] = (PROC)Ps4OglApiDepthRange;
    Ps4OglProcTable.Entries[289] = (PROC)Ps4OglApiFrustum;
    Ps4OglProcTable.Entries[290] = (PROC)Ps4OglApiLoadIdentity;
    Ps4OglProcTable.Entries[291] = (PROC)Ps4OglApiLoadMatrixf;
    Ps4OglProcTable.Entries[292] = (PROC)Ps4OglApiLoadMatrixd;
    Ps4OglProcTable.Entries[293] = (PROC)Ps4OglApiMatrixMode;
    Ps4OglProcTable.Entries[294] = (PROC)Ps4OglApiMultMatrixf;
    Ps4OglProcTable.Entries[295] = (PROC)Ps4OglApiMultMatrixd;
    Ps4OglProcTable.Entries[296] = (PROC)Ps4OglApiOrtho;
    Ps4OglProcTable.Entries[297] = (PROC)Ps4OglApiPopMatrix;
    Ps4OglProcTable.Entries[298] = (PROC)Ps4OglApiPushMatrix;
    Ps4OglProcTable.Entries[299] = (PROC)Ps4OglApiRotated;
    Ps4OglProcTable.Entries[300] = (PROC)Ps4OglApiRotatef;
    Ps4OglProcTable.Entries[301] = (PROC)Ps4OglApiScaled;
    Ps4OglProcTable.Entries[302] = (PROC)Ps4OglApiScalef;
    Ps4OglProcTable.Entries[303] = (PROC)Ps4OglApiTranslated;
    Ps4OglProcTable.Entries[304] = (PROC)Ps4OglApiTranslatef;
    Ps4OglProcTable.Entries[305] = (PROC)Ps4OglApiViewport;
    Ps4OglProcTable.Entries[306] = (PROC)Ps4OglApiArrayElement;
    Ps4OglProcTable.Entries[308] = (PROC)Ps4OglApiColorPointer;
    Ps4OglProcTable.Entries[309] = (PROC)Ps4OglApiDisableClientState;
    Ps4OglProcTable.Entries[313] = (PROC)Ps4OglApiEnableClientState;
    Ps4OglProcTable.Entries[318] = (PROC)Ps4OglApiNormalPointer;
    Ps4OglProcTable.Entries[317] = (PROC)Ps4OglApiInterleavedArrays;
    Ps4OglProcTable.Entries[319] = (PROC)Ps4OglApiPolygonOffset;
    Ps4OglProcTable.Entries[320] = (PROC)Ps4OglApiTexCoordPointer;
    Ps4OglProcTable.Entries[321] = (PROC)Ps4OglApiVertexPointer;
    Ps4OglProcTable.Entries[329] = (PROC)Ps4OglApiGetPointerv;

    Ps4OglProcTable.Entries[PS4OGL_IDX_TEX_PARAMETERF]            = (PROC)Ps4OglFbo_glTexParameterf;
    Ps4OglProcTable.Entries[PS4OGL_IDX_TEX_PARAMETERFV]           = (PROC)Ps4OglFbo_glTexParameterfv;
    Ps4OglProcTable.Entries[PS4OGL_IDX_TEX_PARAMETERI]            = (PROC)Ps4OglFbo_glTexParameteri;
    Ps4OglProcTable.Entries[PS4OGL_IDX_TEX_PARAMETERIV]           = (PROC)Ps4OglFbo_glTexParameteriv;
    Ps4OglProcTable.Entries[PS4OGL_IDX_TEX_IMAGE_1D]              = (PROC)Ps4OglFbo_glTexImage1D;
    Ps4OglProcTable.Entries[PS4OGL_IDX_TEX_IMAGE_2D]              = (PROC)Ps4OglFbo_glTexImage2D;
    Ps4OglProcTable.Entries[PS4OGL_IDX_DRAW_BUFFER]               = (PROC)Ps4OglApiDrawBuffer;
    Ps4OglProcTable.Entries[PS4OGL_IDX_CLEAR]                     = (PROC)Ps4OglApiClear;
    Ps4OglProcTable.Entries[PS4OGL_IDX_COLOR_MASK]                = (PROC)Ps4OglApiColorMask;
    Ps4OglProcTable.Entries[PS4OGL_IDX_DISABLE]                   = (PROC)Ps4OglApiDisable;
    Ps4OglProcTable.Entries[PS4OGL_IDX_ENABLE]                    = (PROC)Ps4OglApiEnable;
    Ps4OglProcTable.Entries[PS4OGL_IDX_FINISH]                    = (PROC)Ps4OglApiFinish;
    Ps4OglProcTable.Entries[PS4OGL_IDX_FLUSH]                     = (PROC)Ps4OglApiFlush;
    Ps4OglProcTable.Entries[PS4OGL_IDX_BLEND_FUNC]                = (PROC)Ps4OglApiBlendFunc;
    Ps4OglProcTable.Entries[PS4OGL_IDX_PIXEL_STOREF]              = (PROC)Ps4OglApiPixelStoref;
    Ps4OglProcTable.Entries[PS4OGL_IDX_PIXEL_STOREI]              = (PROC)Ps4OglApiPixelStorei;
    Ps4OglProcTable.Entries[PS4OGL_IDX_READ_BUFFER]               = (PROC)Ps4OglApiReadBuffer;
    Ps4OglProcTable.Entries[PS4OGL_IDX_READ_PIXELS]               = (PROC)Ps4OglApiReadPixels;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_BOOLEANV]              = (PROC)Ps4OglApiGetBooleanv;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_DOUBLEV]               = (PROC)Ps4OglApiGetDoublev;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_FLOATV]                = (PROC)Ps4OglApiGetFloatv;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_INTEGERV]              = (PROC)Ps4OglApiGetIntegerv;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_STRING]                = (PROC)Ps4OglApiGetString;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_TEX_IMAGE]             = (PROC)Ps4OglFbo_glGetTexImage;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_TEX_PARAMETERFV]       = (PROC)Ps4OglFbo_glGetTexParameterfv;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_TEX_PARAMETERIV]       = (PROC)Ps4OglFbo_glGetTexParameteriv;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_TEX_LEVEL_PARAMETERFV] = (PROC)Ps4OglApiGetTexLevelParameterfv;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GET_TEX_LEVEL_PARAMETERIV] = (PROC)Ps4OglFbo_glGetTexLevelParameteriv;
    Ps4OglProcTable.Entries[PS4OGL_IDX_IS_ENABLED]                = (PROC)Ps4OglApiIsEnabled;
    Ps4OglProcTable.Entries[PS4OGL_IDX_BIND_TEXTURE]              = (PROC)Ps4OglFbo_glBindTexture;
    Ps4OglProcTable.Entries[PS4OGL_IDX_DRAW_ARRAYS]               = (PROC)Ps4OglApiDrawArrays;
    Ps4OglProcTable.Entries[PS4OGL_IDX_DRAW_ELEMENTS]             = (PROC)Ps4OglApiDrawElements;
    Ps4OglProcTable.Entries[PS4OGL_IDX_COPY_TEX_IMAGE_1D]         = (PROC)Ps4OglFbo_glCopyTexImage1D;
    Ps4OglProcTable.Entries[PS4OGL_IDX_COPY_TEX_IMAGE_2D]         = (PROC)Ps4OglFbo_glCopyTexImage2D;
    Ps4OglProcTable.Entries[PS4OGL_IDX_COPY_TEX_SUB_IMAGE_1D]     = (PROC)Ps4OglFbo_glCopyTexSubImage1D;
    Ps4OglProcTable.Entries[PS4OGL_IDX_COPY_TEX_SUB_IMAGE_2D]     = (PROC)Ps4OglFbo_glCopyTexSubImage2D;
    Ps4OglProcTable.Entries[PS4OGL_IDX_DELETE_TEXTURES]           = (PROC)Ps4OglFbo_glDeleteTextures;
    Ps4OglProcTable.Entries[PS4OGL_IDX_GEN_TEXTURES]              = (PROC)Ps4OglFbo_glGenTextures;
    Ps4OglProcTable.Entries[PS4OGL_IDX_IS_TEXTURE]                = (PROC)Ps4OglFbo_glIsTexture;
    Ps4OglProcTable.Entries[PS4OGL_IDX_TEX_SUB_IMAGE_1D]          = (PROC)Ps4OglFbo_glTexSubImage1D;
    Ps4OglProcTable.Entries[PS4OGL_IDX_TEX_SUB_IMAGE_2D]          = (PROC)Ps4OglFbo_glTexSubImage2D;

    Ps4OglCoreProcTable = Ps4OglProcTable;
#define USE_GL_FUNC(Name, Args, CallArgs, Offset, Stack) \
    if (!Ps4OglRetainsCoreIcdEntry(Offset)) \
        Ps4OglCoreProcTable.Entries[Offset] = (PROC)Ps4OglCoreReject##Name;
#include "glfuncs.h"
#undef USE_GL_FUNC
#undef USE_GL_FUNC_RET
}

/* =========================================================================
 * Host Callbacks for ps4ogl_gl3.c
 * ========================================================================= */

PPS4OGL_GL3_STATE
Ps4OglGetCurrentGl3State(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    return (Context != NULL) ? Context->Gl3State : NULL;
}

PPS4OGL_GL3_INPUT_STATE
Ps4OglGetCurrentGl3InputState(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    return Context != NULL ? Context->Gl3Input : NULL;
}

BOOL
Ps4OglIsCurrentCoreProfile(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    return Context != NULL && Context->CoreProfile;
}

INT
Ps4OglGetCurrentContextFlags(VOID)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    return Context != NULL ? Context->ContextFlags : 0;
}

VOID
Ps4OglGetCurrentProfile(
    _Out_ INT *MajorVersion,
    _Out_ INT *MinorVersion,
    _Out_ BOOL *CoreProfile)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context != NULL)
    {
        *MajorVersion = Context->MajorVersion;
        *MinorVersion = Context->MinorVersion;
        *CoreProfile = Context->CoreProfile;
    }
    else
    {
        *MajorVersion = 3;
        *MinorVersion = 3;
        *CoreProfile = FALSE;
    }
}

LPCSTR
Ps4OglGetExtensionNameByIndex(
    _In_ GLuint Index)
{
    GLuint I;
    for (I = 0; Ps4OglExtensionList[I] != NULL; I++)
    {
        if (I == Index)
            return Ps4OglExtensionList[I];
    }
    return NULL;
}

/* =========================================================================
 * WGL Extensions (ARB / EXT)
 * ========================================================================= */

static const char *WINAPI
Ps4OglWglGetExtensionsStringARB(HDC Hdc)
{
    UNREFERENCED_PARAMETER(Hdc);
    return Ps4OglWglExtensionsString;
}

static const char *WINAPI
Ps4OglWglGetExtensionsStringEXT(void)
{
    return Ps4OglWglExtensionsString;
}

static BOOL WINAPI
Ps4OglWglSwapIntervalEXT(int Interval)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL || Context->Hwnd == NULL)
    {
        SetLastError(ERROR_DC_NOT_FOUND);
        return FALSE;
    }
    if (Interval < 0)
    {
        SetLastError(ERROR_INVALID_DATA);
        return FALSE;
    }
    /* Keep both values distinguishable from an unset window property. */
    return SetPropW(Context->Hwnd, Ps4OglSwapIntervalProperty,
                    (HANDLE)(ULONG_PTR)(Interval > 0 ? 2u : 1u));
}

static int WINAPI
Ps4OglWglGetSwapIntervalEXT(void)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    return Ps4OglGetDrawableSwapInterval(Context != NULL ? Context->Hwnd : NULL);
}

/* WGL_ARB_pixel_format / WGL_ARB_pbuffer / WGL_ARB_make_current_read constants */
#ifndef WGL_NUMBER_PIXEL_FORMATS_ARB
#define WGL_NUMBER_PIXEL_FORMATS_ARB            0x2000
#define WGL_DRAW_TO_WINDOW_ARB                  0x2001
#define WGL_DRAW_TO_BITMAP_ARB                  0x2002
#define WGL_ACCELERATION_ARB                    0x2003
#define WGL_NEED_PALETTE_ARB                    0x2004
#define WGL_NEED_SYSTEM_PALETTE_ARB             0x2005
#define WGL_SWAP_LAYER_BUFFERS_ARB              0x2006
#define WGL_SWAP_METHOD_ARB                     0x2007
#define WGL_NUMBER_OVERLAYS_ARB                 0x2008
#define WGL_NUMBER_UNDERLAYS_ARB                0x2009
#define WGL_TRANSPARENT_ARB                     0x200A
#define WGL_SHARE_DEPTH_ARB                     0x200C
#define WGL_SHARE_STENCIL_ARB                   0x200D
#define WGL_SHARE_ACCUM_ARB                     0x200E
#define WGL_SUPPORT_GDI_ARB                     0x200F
#define WGL_SUPPORT_OPENGL_ARB                  0x2010
#define WGL_DOUBLE_BUFFER_ARB                   0x2011
#define WGL_STEREO_ARB                          0x2012
#define WGL_PIXEL_TYPE_ARB                      0x2013
#define WGL_COLOR_BITS_ARB                      0x2014
#define WGL_RED_BITS_ARB                        0x2015
#define WGL_RED_SHIFT_ARB                       0x2016
#define WGL_GREEN_BITS_ARB                      0x2017
#define WGL_GREEN_SHIFT_ARB                     0x2018
#define WGL_BLUE_BITS_ARB                       0x2019
#define WGL_BLUE_SHIFT_ARB                      0x201A
#define WGL_ALPHA_BITS_ARB                      0x201B
#define WGL_ALPHA_SHIFT_ARB                     0x201C
#define WGL_ACCUM_BITS_ARB                      0x201D
#define WGL_ACCUM_RED_BITS_ARB                  0x201E
#define WGL_ACCUM_GREEN_BITS_ARB                0x201F
#define WGL_ACCUM_BLUE_BITS_ARB                 0x2020
#define WGL_ACCUM_ALPHA_BITS_ARB                0x2021
#define WGL_DEPTH_BITS_ARB                      0x2022
#define WGL_STENCIL_BITS_ARB                    0x2023
#define WGL_AUX_BUFFERS_ARB                     0x2024
#define WGL_NO_ACCELERATION_ARB                 0x2025
#define WGL_GENERIC_ACCELERATION_ARB            0x2026
#define WGL_FULL_ACCELERATION_ARB               0x2027
#define WGL_SWAP_EXCHANGE_ARB                   0x2028
#define WGL_SWAP_COPY_ARB                       0x2029
#define WGL_SWAP_UNDEFINED_ARB                  0x202A
#define WGL_TYPE_RGBA_ARB                       0x202B
#define WGL_TYPE_COLORINDEX_ARB                 0x202C
#endif
#ifndef WGL_DRAW_TO_PBUFFER_ARB
#define WGL_DRAW_TO_PBUFFER_ARB                 0x202D
#define WGL_MAX_PBUFFER_PIXELS_ARB              0x202E
#define WGL_MAX_PBUFFER_WIDTH_ARB               0x202F
#define WGL_MAX_PBUFFER_HEIGHT_ARB              0x2030
#define WGL_PBUFFER_LARGEST_ARB                 0x2033
#define WGL_PBUFFER_WIDTH_ARB                   0x2034
#define WGL_PBUFFER_HEIGHT_ARB                  0x2035
#define WGL_PBUFFER_LOST_ARB                    0x2036
#endif
#ifndef WGL_SAMPLE_BUFFERS_ARB
#define WGL_SAMPLE_BUFFERS_ARB                  0x2041
#define WGL_SAMPLES_ARB                         0x2042
#endif
#ifndef WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB
#define WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB        0x20A9
#endif
#ifndef WGL_TYPE_RGBA_FLOAT_ARB
#define WGL_TYPE_RGBA_FLOAT_ARB                 0x21A0
#endif

#define PS4OGL_PBUFFER_MAGIC                    0x34425050u /* 'PPB4' */
#define PS4OGL_MAX_PBUFFER_DIM                  4096

typedef struct _PS4OGL_PBUFFER
{
    ULONG Magic;
    HDC MemDc;
    HBITMAP Dib;
    HBITMAP OldBmp;
    PVOID Bits;
    INT Width;
    INT Height;
    INT PixelFormat;
    BOOL DcActive;
} PS4OGL_PBUFFER, *PPS4OGL_PBUFFER;

typedef BOOL (WINAPI *PFN_WGL_MAKE_CURRENT)(HDC, HGLRC);

static BOOL
Ps4OglQueryPixelFormatAttrib(
    _In_ INT PixelFormat,
    _In_ INT Attrib,
    _Out_ INT *OutVal)
{
    BOOL DoubleBuf = (PixelFormat == 1);

    if (Attrib == WGL_NUMBER_PIXEL_FORMATS_ARB)
    {
        *OutVal = PS4OGL_PIXEL_FORMAT_COUNT;
        return TRUE;
    }

    if (PixelFormat < 1 || PixelFormat > PS4OGL_PIXEL_FORMAT_COUNT)
        return FALSE;

    switch (Attrib)
    {
        case WGL_DRAW_TO_WINDOW_ARB:            *OutVal = TRUE; break;
        case WGL_DRAW_TO_BITMAP_ARB:            *OutVal = FALSE; break;
        case WGL_DRAW_TO_PBUFFER_ARB:           *OutVal = TRUE; break;
        case WGL_ACCELERATION_ARB:              *OutVal = WGL_FULL_ACCELERATION_ARB; break;
        case WGL_NEED_PALETTE_ARB:              *OutVal = FALSE; break;
        case WGL_NEED_SYSTEM_PALETTE_ARB:       *OutVal = FALSE; break;
        case WGL_SWAP_LAYER_BUFFERS_ARB:        *OutVal = FALSE; break;
        case WGL_SWAP_METHOD_ARB:               *OutVal = WGL_SWAP_COPY_ARB; break;
        case WGL_NUMBER_OVERLAYS_ARB:           *OutVal = 0; break;
        case WGL_NUMBER_UNDERLAYS_ARB:          *OutVal = 0; break;
        case WGL_TRANSPARENT_ARB:               *OutVal = FALSE; break;
        case WGL_SHARE_DEPTH_ARB:               *OutVal = TRUE; break;
        case WGL_SHARE_STENCIL_ARB:             *OutVal = TRUE; break;
        case WGL_SHARE_ACCUM_ARB:               *OutVal = FALSE; break;
        case WGL_SUPPORT_GDI_ARB:               *OutVal = FALSE; break;
        case WGL_SUPPORT_OPENGL_ARB:            *OutVal = TRUE; break;
        case WGL_DOUBLE_BUFFER_ARB:             *OutVal = DoubleBuf ? TRUE : FALSE; break;
        case WGL_STEREO_ARB:                    *OutVal = FALSE; break;
        case WGL_PIXEL_TYPE_ARB:                *OutVal = WGL_TYPE_RGBA_ARB; break;
        case WGL_COLOR_BITS_ARB:                *OutVal = 32; break;
        case WGL_RED_BITS_ARB:                  *OutVal = 8; break;
        case WGL_RED_SHIFT_ARB:                 *OutVal = 16; break;
        case WGL_GREEN_BITS_ARB:                *OutVal = 8; break;
        case WGL_GREEN_SHIFT_ARB:               *OutVal = 8; break;
        case WGL_BLUE_BITS_ARB:                 *OutVal = 8; break;
        case WGL_BLUE_SHIFT_ARB:                *OutVal = 0; break;
        case WGL_ALPHA_BITS_ARB:                *OutVal = 8; break;
        case WGL_ALPHA_SHIFT_ARB:               *OutVal = 24; break;
        case WGL_ACCUM_BITS_ARB:
        case WGL_ACCUM_RED_BITS_ARB:
        case WGL_ACCUM_GREEN_BITS_ARB:
        case WGL_ACCUM_BLUE_BITS_ARB:
        case WGL_ACCUM_ALPHA_BITS_ARB:          *OutVal = 0; break;
        case WGL_DEPTH_BITS_ARB:                *OutVal = 24; break;
        case WGL_STENCIL_BITS_ARB:              *OutVal = 8; break;
        case WGL_AUX_BUFFERS_ARB:               *OutVal = 0; break;
        case WGL_SAMPLE_BUFFERS_ARB:            *OutVal = 0; break;
        case WGL_SAMPLES_ARB:                   *OutVal = 0; break;
        case WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB:  *OutVal = TRUE; break;
        case WGL_MAX_PBUFFER_WIDTH_ARB:         *OutVal = PS4OGL_MAX_PBUFFER_DIM; break;
        case WGL_MAX_PBUFFER_HEIGHT_ARB:        *OutVal = PS4OGL_MAX_PBUFFER_DIM; break;
        case WGL_MAX_PBUFFER_PIXELS_ARB:        *OutVal = PS4OGL_MAX_PBUFFER_DIM * PS4OGL_MAX_PBUFFER_DIM; break;
        default:
            return FALSE;
    }

    return TRUE;
}

static BOOL WINAPI
Ps4OglWglGetPixelFormatAttribivARB(
    HDC Hdc,
    int iPixelFormat,
    int iLayerPlane,
    UINT nAttributes,
    const int *piAttributes,
    int *piValues)
{
    UINT I;

    if (Hdc == NULL || piAttributes == NULL || piValues == NULL || iLayerPlane != 0)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    for (I = 0; I < nAttributes; I++)
    {
        if (!Ps4OglQueryPixelFormatAttrib(iPixelFormat, piAttributes[I], &piValues[I]))
        {
            SetLastError(ERROR_INVALID_DATA);
            return FALSE;
        }
    }

    return TRUE;
}

static BOOL WINAPI
Ps4OglWglGetPixelFormatAttribfvARB(
    HDC Hdc,
    int iPixelFormat,
    int iLayerPlane,
    UINT nAttributes,
    const int *piAttributes,
    FLOAT *pfValues)
{
    UINT I;

    if (Hdc == NULL || piAttributes == NULL || pfValues == NULL || iLayerPlane != 0)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    for (I = 0; I < nAttributes; I++)
    {
        INT Val = 0;
        if (!Ps4OglQueryPixelFormatAttrib(iPixelFormat, piAttributes[I], &Val))
        {
            SetLastError(ERROR_INVALID_DATA);
            return FALSE;
        }
        pfValues[I] = (FLOAT)Val;
    }

    return TRUE;
}

static BOOL
Ps4OglMatchPixelFormatAttrib(
    _In_ INT PixelFormat,
    _In_ INT Key,
    _In_ INT Req)
{
    INT Val = 0;

    if (!Ps4OglQueryPixelFormatAttrib(PixelFormat, Key, &Val))
        return TRUE; /* ignore unrecognized optional hints */

    switch (Key)
    {
        /* Exact-match boolean/enum attributes */
        case WGL_DRAW_TO_WINDOW_ARB:
        case WGL_DRAW_TO_BITMAP_ARB:
        case WGL_DRAW_TO_PBUFFER_ARB:
        case WGL_SUPPORT_GDI_ARB:
        case WGL_SUPPORT_OPENGL_ARB:
        case WGL_DOUBLE_BUFFER_ARB:
        case WGL_STEREO_ARB:
        case WGL_NEED_PALETTE_ARB:
        case WGL_NEED_SYSTEM_PALETTE_ARB:
        case WGL_SWAP_LAYER_BUFFERS_ARB:
        case WGL_TRANSPARENT_ARB:
        case WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB:
            return (Val != 0) == (Req != 0);

        case WGL_PIXEL_TYPE_ARB:
            return (Val == Req);

        case WGL_ACCELERATION_ARB:
            return (Req == 0 || Val == Req);

        case WGL_SWAP_METHOD_ARB:
            return (Req == 0 || Req == WGL_SWAP_UNDEFINED_ARB || Val == Req);

        /* Minimum-value attributes per WGL_ARB_pixel_format spec */
        case WGL_COLOR_BITS_ARB:
        case WGL_RED_BITS_ARB:
        case WGL_GREEN_BITS_ARB:
        case WGL_BLUE_BITS_ARB:
        case WGL_ALPHA_BITS_ARB:
        case WGL_DEPTH_BITS_ARB:
        case WGL_STENCIL_BITS_ARB:
        case WGL_ACCUM_BITS_ARB:
        case WGL_ACCUM_RED_BITS_ARB:
        case WGL_ACCUM_GREEN_BITS_ARB:
        case WGL_ACCUM_BLUE_BITS_ARB:
        case WGL_ACCUM_ALPHA_BITS_ARB:
        case WGL_AUX_BUFFERS_ARB:
        case WGL_SAMPLE_BUFFERS_ARB:
        case WGL_SAMPLES_ARB:
            return (Val >= Req);

        default:
            return TRUE;
    }
}

static BOOL WINAPI
Ps4OglWglChoosePixelFormatARB(
    HDC Hdc,
    const int *piAttribIList,
    const FLOAT *pfAttribFList,
    UINT nMaxFormats,
    int *piFormats,
    UINT *nNumFormats)
{
    INT Fmt;
    UINT Found = 0;

    if (Hdc == NULL || nNumFormats == NULL || (nMaxFormats > 0 && piFormats == NULL))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    *nNumFormats = 0;

    for (Fmt = 1; Fmt <= PS4OGL_PIXEL_FORMAT_COUNT; Fmt++)
    {
        BOOL Match = TRUE;
        INT I;

        if (piAttribIList != NULL)
        {
            for (I = 0; piAttribIList[I] != 0; I += 2)
            {
                if (!Ps4OglMatchPixelFormatAttrib(Fmt, piAttribIList[I], piAttribIList[I + 1]))
                {
                    Match = FALSE;
                    break;
                }
            }
        }

        if (Match && pfAttribFList != NULL)
        {
            for (I = 0; pfAttribFList[I] != 0.0f; I += 2)
            {
                if (!Ps4OglMatchPixelFormatAttrib(Fmt, (INT)pfAttribFList[I], (INT)pfAttribFList[I + 1]))
                {
                    Match = FALSE;
                    break;
                }
            }
        }

        if (Match)
        {
            if (Found < nMaxFormats)
                piFormats[Found] = Fmt;
            Found++;
        }
    }

    *nNumFormats = Found;
    return TRUE;
}

static BOOL WINAPI
Ps4OglWglMakeContextCurrentARB(
    HDC hDrawDC,
    HDC hReadDC,
    HGLRC hglrc)
{
    HMODULE Opengl32;
    PFN_WGL_MAKE_CURRENT MakeCurrent;
    INT DrawFormat, ReadFormat;
    BOOL Ok;

    if (hglrc != NULL && (hDrawDC == NULL || hReadDC == NULL))
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (hglrc != NULL)
    {
        DrawFormat = GetPixelFormat(hDrawDC);
        ReadFormat = GetPixelFormat(hReadDC);
        if (DrawFormat > 0 && ReadFormat > 0 && DrawFormat != ReadFormat)
        {
#ifndef ERROR_INCOMPATIBLE_DEVICE_CONTEXTS_ARB
#define ERROR_INCOMPATIBLE_DEVICE_CONTEXTS_ARB 0x2054
#endif
            SetLastError(ERROR_INCOMPATIBLE_DEVICE_CONTEXTS_ARB);
            return FALSE;
        }
    }

    Opengl32 = GetModuleHandleW(L"opengl32.dll");
    if (Opengl32 == NULL)
    {
        SetLastError(ERROR_MOD_NOT_FOUND);
        return FALSE;
    }

    MakeCurrent = (PFN_WGL_MAKE_CURRENT)GetProcAddress(Opengl32, "wglMakeCurrent");
    if (MakeCurrent == NULL)
    {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }

    Ok = MakeCurrent(hDrawDC, hglrc);
    if (Ok && hglrc != NULL)
    {
        PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
        if (Context != NULL)
            Context->ReadHdc = (hReadDC != NULL) ? hReadDC : hDrawDC;
    }
    return Ok;
}

static HDC WINAPI
Ps4OglWglGetCurrentReadDCARB(void)
{
    PPS4OGL_CONTEXT Context = Ps4OglCurrentContext();
    if (Context == NULL)
        return NULL;
    return (Context->ReadHdc != NULL) ? Context->ReadHdc : Context->Hdc;
}

static HANDLE WINAPI
Ps4OglWglCreatePbufferARB(
    HDC Hdc,
    int iPixelFormat,
    int iWidth,
    int iHeight,
    const int *piAttribList)
{
    PPS4OGL_PBUFFER Pbuf;
    BITMAPINFO Bmi;
    BOOL Largest = FALSE;

    if (Hdc == NULL ||
        iPixelFormat < 1 || iPixelFormat > PS4OGL_PIXEL_FORMAT_COUNT ||
        iWidth <= 0 || iHeight <= 0)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    if (piAttribList != NULL)
    {
        INT I = 0;
        while (piAttribList[I] != 0)
        {
            switch (piAttribList[I])
            {
                case WGL_PBUFFER_LARGEST_ARB:
                    Largest = (piAttribList[I + 1] != 0);
                    break;
                default:
                    SetLastError(ERROR_INVALID_PARAMETER);
                    return NULL;
            }
            I += 2;
        }
    }

    if (iWidth > PS4OGL_MAX_PBUFFER_DIM || iHeight > PS4OGL_MAX_PBUFFER_DIM)
    {
        if (!Largest)
        {
            SetLastError(ERROR_NO_SYSTEM_RESOURCES);
            return NULL;
        }
        if (iWidth > PS4OGL_MAX_PBUFFER_DIM) iWidth = PS4OGL_MAX_PBUFFER_DIM;
        if (iHeight > PS4OGL_MAX_PBUFFER_DIM) iHeight = PS4OGL_MAX_PBUFFER_DIM;
    }

    Pbuf = (PPS4OGL_PBUFFER)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Pbuf));
    if (Pbuf == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }

    Pbuf->MemDc = CreateCompatibleDC(Hdc);
    if (Pbuf->MemDc == NULL)
    {
        HeapFree(GetProcessHeap(), 0, Pbuf);
        return NULL;
    }

    ZeroMemory(&Bmi, sizeof(Bmi));
    Bmi.bmiHeader.biSize = sizeof(Bmi.bmiHeader);
    Bmi.bmiHeader.biWidth = iWidth;
    Bmi.bmiHeader.biHeight = -iHeight;
    Bmi.bmiHeader.biPlanes = 1;
    Bmi.bmiHeader.biBitCount = 32;
    Bmi.bmiHeader.biCompression = BI_RGB;

    Pbuf->Dib = CreateDIBSection(Pbuf->MemDc, &Bmi, DIB_RGB_COLORS, &Pbuf->Bits, NULL, 0);
    if (Pbuf->Dib == NULL)
    {
        DeleteDC(Pbuf->MemDc);
        HeapFree(GetProcessHeap(), 0, Pbuf);
        return NULL;
    }

    Pbuf->OldBmp = (HBITMAP)SelectObject(Pbuf->MemDc, Pbuf->Dib);
    Pbuf->Magic = PS4OGL_PBUFFER_MAGIC;
    Pbuf->Width = iWidth;
    Pbuf->Height = iHeight;
    Pbuf->PixelFormat = iPixelFormat;
    return (HANDLE)Pbuf;
}

static HDC WINAPI
Ps4OglWglGetPbufferDCARB(HANDLE hPbuffer)
{
    PPS4OGL_PBUFFER Pbuf = (PPS4OGL_PBUFFER)hPbuffer;
    if (Pbuf == NULL || Pbuf->Magic != PS4OGL_PBUFFER_MAGIC)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return NULL;
    }
    Pbuf->DcActive = TRUE;
    return Pbuf->MemDc;
}

static int WINAPI
Ps4OglWglReleasePbufferDCARB(HANDLE hPbuffer, HDC Hdc)
{
    PPS4OGL_PBUFFER Pbuf = (PPS4OGL_PBUFFER)hPbuffer;
    if (Pbuf == NULL || Pbuf->Magic != PS4OGL_PBUFFER_MAGIC || Hdc != Pbuf->MemDc)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    if (!Pbuf->DcActive)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    Pbuf->DcActive = FALSE;
    return 1;
}

static BOOL WINAPI
Ps4OglWglDestroyPbufferARB(HANDLE hPbuffer)
{
    PPS4OGL_PBUFFER Pbuf = (PPS4OGL_PBUFFER)hPbuffer;
    if (Pbuf == NULL || Pbuf->Magic != PS4OGL_PBUFFER_MAGIC)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (Pbuf->DcActive)
    {
        SetLastError(ERROR_BUSY);
        return FALSE;
    }
    Pbuf->Magic = 0;
    if (Pbuf->MemDc != NULL)
    {
        if (Pbuf->OldBmp != NULL)
            SelectObject(Pbuf->MemDc, Pbuf->OldBmp);
        DeleteDC(Pbuf->MemDc);
    }
    if (Pbuf->Dib != NULL)
        DeleteObject(Pbuf->Dib);
    HeapFree(GetProcessHeap(), 0, Pbuf);
    return TRUE;
}

static BOOL WINAPI
Ps4OglWglQueryPbufferARB(HANDLE hPbuffer, int iAttribute, int *piValue)
{
    PPS4OGL_PBUFFER Pbuf = (PPS4OGL_PBUFFER)hPbuffer;
    if (Pbuf == NULL || Pbuf->Magic != PS4OGL_PBUFFER_MAGIC || piValue == NULL)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    switch (iAttribute)
    {
        case WGL_PBUFFER_WIDTH_ARB:  *piValue = Pbuf->Width; return TRUE;
        case WGL_PBUFFER_HEIGHT_ARB: *piValue = Pbuf->Height; return TRUE;
        case WGL_PBUFFER_LOST_ARB:   *piValue = 0; return TRUE;
        default:
            SetLastError(ERROR_INVALID_DATA);
            return FALSE;
    }
}

static HGLRC WINAPI
Ps4OglWglCreateContextAttribsARB(
    HDC Hdc,
    HGLRC ShareContext,
    const int *AttribList)
{
    PS4OGL_PENDING_ATTRIBS Pending;
    BOOL ProfileMaskSpecified = FALSE;
    HMODULE Opengl32;
    PFN_WGL_CREATE_CONTEXT CreateCtx;
    PFN_WGL_SHARE_LISTS ShareLists;
    PFN_WGL_DELETE_CONTEXT DeleteCtx;
    HGLRC Result;

    Pending.MajorVersion = 1;
    Pending.MinorVersion = 1;
    Pending.CoreProfile = FALSE;
    Pending.Flags = 0;

    if (AttribList != NULL)
    {
        INT I = 0;
        while (AttribList[I] != 0)
        {
            INT Key = AttribList[I];
            INT Val = AttribList[I + 1];
            I += 2;

            switch (Key)
            {
                case WGL_CONTEXT_MAJOR_VERSION_ARB:
                    Pending.MajorVersion = Val;
                    break;
                case WGL_CONTEXT_MINOR_VERSION_ARB:
                    Pending.MinorVersion = Val;
                    break;
                case WGL_CONTEXT_PROFILE_MASK_ARB:
                    ProfileMaskSpecified = TRUE;
                    if ((Val & WGL_CONTEXT_CORE_PROFILE_BIT_ARB) != 0)
                        Pending.CoreProfile = TRUE;
                    else if ((Val & WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB) != 0)
                        Pending.CoreProfile = FALSE;
                    else
                    {
                        SetLastError(ERROR_INVALID_PARAMETER);
                        return NULL;
                    }
                    break;
                case WGL_CONTEXT_FLAGS_ARB:
                    if ((Val & ~(WGL_CONTEXT_DEBUG_BIT_ARB |
                                 WGL_CONTEXT_FORWARD_COMPATIBLE_BIT_ARB)) != 0)
                    {
                        SetLastError(ERROR_INVALID_PARAMETER);
                        return NULL;
                    }
                    Pending.Flags = Val;
                    break;
                case WGL_CONTEXT_LAYER_PLANE_ARB:
                    if (Val != 0)
                    {
                        SetLastError(ERROR_INVALID_PARAMETER);
                        return NULL;
                    }
                    break;
                default:
                    SetLastError(ERROR_INVALID_PARAMETER);
                    return NULL;
            }
        }
    }

    if (Pending.MajorVersion < 1 ||
        Pending.MajorVersion > PS4OGL_SUPPORTED_MAJOR_VERSION ||
        Pending.MinorVersion < 0 ||
        (Pending.MajorVersion == 1 && Pending.MinorVersion > 5) ||
        (Pending.MajorVersion == PS4OGL_SUPPORTED_MAJOR_VERSION &&
         Pending.MinorVersion > PS4OGL_SUPPORTED_MINOR_VERSION))
    {
        SetLastError(ERROR_INVALID_VERSION_ARB);
        return NULL;
    }

    /* Per WGL_ARB_create_context_profile: default profile for >= 3.2 is Core
     * when WGL_CONTEXT_PROFILE_MASK_ARB is omitted (used by WineD3D!). */
    if (!ProfileMaskSpecified &&
        (Pending.MajorVersion > 3 ||
         (Pending.MajorVersion == 3 && Pending.MinorVersion >= 2)))
    {
        Pending.CoreProfile = TRUE;
    }

    if (Pending.CoreProfile &&
        (Pending.MajorVersion < 3 ||
         (Pending.MajorVersion == 3 && Pending.MinorVersion < 2)))
    {
        SetLastError(ERROR_INVALID_PROFILE_ARB);
        return NULL;
    }

    Opengl32 = GetModuleHandleW(L"opengl32.dll");
    if (Opengl32 == NULL)
    {
        SetLastError(ERROR_MOD_NOT_FOUND);
        return NULL;
    }

    CreateCtx = (PFN_WGL_CREATE_CONTEXT)GetProcAddress(Opengl32, "wglCreateContext");
    ShareLists = (PFN_WGL_SHARE_LISTS)GetProcAddress(Opengl32, "wglShareLists");
    DeleteCtx = (PFN_WGL_DELETE_CONTEXT)GetProcAddress(Opengl32, "wglDeleteContext");
    if (CreateCtx == NULL)
    {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return NULL;
    }

    if (Ps4OglTlsPendingAttribs != TLS_OUT_OF_INDEXES)
        TlsSetValue(Ps4OglTlsPendingAttribs, &Pending);

    Result = CreateCtx(Hdc);

    if (Ps4OglTlsPendingAttribs != TLS_OUT_OF_INDEXES)
        TlsSetValue(Ps4OglTlsPendingAttribs, NULL);

    if (Result != NULL && ShareContext != NULL && ShareLists != NULL)
    {
        if (!ShareLists(ShareContext, Result) && DeleteCtx != NULL)
        {
            DeleteCtx(Result);
            return NULL;
        }
    }

    return Result;
}

/* =========================================================================
 * OpenGL ICD Exports (ps4ogl.spec)
 * ========================================================================= */

BOOL WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Instance);
        InitializeCriticalSection(&Ps4OglContextListLock);
        Ps4OglContextListLockInit = TRUE;
        Ps4OglTlsPendingAttribs = TlsAlloc();
        Ps4OglTlsCurrentContext = TlsAlloc();
        Ps4OglInitializeProcTable();
    }
    else if (Reason == DLL_PROCESS_DETACH)
    {
        if (Ps4OglTlsPendingAttribs != TLS_OUT_OF_INDEXES)
        {
            TlsFree(Ps4OglTlsPendingAttribs);
            Ps4OglTlsPendingAttribs = TLS_OUT_OF_INDEXES;
        }
        if (Ps4OglTlsCurrentContext != TLS_OUT_OF_INDEXES)
        {
            TlsFree(Ps4OglTlsCurrentContext);
            Ps4OglTlsCurrentContext = TLS_OUT_OF_INDEXES;
        }
        if (Ps4OglContextListLockInit)
        {
            DeleteCriticalSection(&Ps4OglContextListLock);
            Ps4OglContextListLockInit = FALSE;
        }
    }
    return TRUE;
}

BOOL WINAPI
DrvValidateVersion(
    _In_ DWORD Version)
{
    return Version <= 2u;
}

VOID WINAPI
DrvSetCallbackProcs(
    _In_ INT Count,
    _In_reads_(Count) PROC *Procs)
{
    if (Procs == NULL)
        return;
    if (Count >= 1)
        Ps4OglSetCurrentValue = (PFN_PS4OGL_SET_CURRENT_VALUE)Procs[0];
    if (Count >= 2)
        Ps4OglGetCurrentValue = (PFN_PS4OGL_GET_CURRENT_VALUE)Procs[1];
    if (Count >= 5)
        Ps4OglPresentBuffersCb = (PFN_PS4OGL_PRESENT_BUFFERS)Procs[4];
    if (Count >= 6)
        Ps4OglGetAdapterLuidCb = (PFN_PS4OGL_GET_ADAPTER_LUID)Procs[5];
}

BOOL WINAPI
DrvCopyContext(
    _In_ DHGLRC SourceHandle,
    _In_ DHGLRC DestinationHandle,
    _In_ UINT Mask)
{
    PPS4OGL_CONTEXT Src = Ps4OglValidateContext(SourceHandle);
    PPS4OGL_CONTEXT Dst = Ps4OglValidateContext(DestinationHandle);

    if (Src == NULL || Dst == NULL)
        return FALSE;
    if (Mask != 0u)
    {
        Ps4OglNativeSetError(&Dst->Native, GL_INVALID_OPERATION, "wglCopyContext");
        return FALSE;
    }
    return TRUE;
}

static PPS4OGL_SHARED_STATE
Ps4OglCreateSharedState(
    _In_ HDC Hdc,
    _In_ BOOL CoreProfile)
{
    PPS4OGL_SHARED_STATE Shared;
    PS4OGL_FBO_HOST Host;
    NTSTATUS Status;

    Shared = (PPS4OGL_SHARED_STATE)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Shared));
    if (Shared == NULL)
        return NULL;

    Shared->Signature = PS4OGL_SHARED_SIGNATURE;
    Shared->RefCount = 1;

    /* Connect to PS4 WDDM KMD via ps4kmt (owned by SharedState so DrvShareLists
     * contexts share one KMT BO handle namespace and lifetime). */
    Status = Ps4KmtOpenFromHdc(Hdc, &Shared->KmtDevice);
    if (!NT_SUCCESS(Status))
        Status = Ps4KmtOpen(&Shared->KmtDevice);
    if (NT_SUCCESS(Status) && Shared->KmtDevice != NULL)
    {
        Status = Ps4KmtQueryInfo(Shared->KmtDevice, &Shared->GpuInfo);
        if (NT_SUCCESS(Status))
        {
            Shared->HasHwGfx3d =
                ((Shared->GpuInfo.Caps & PS4GPU_CAP_GFX3D_PIPELINE) != 0) &&
                NT_SUCCESS(Shared->GpuInfo.HwInitStatus);
        }
    }

    Shared->Gl3State = Ps4OglGl3CreateState(CoreProfile);
    if (Shared->Gl3State == NULL)
    {
        if (Shared->KmtDevice != NULL)
            Ps4KmtClose(Shared->KmtDevice);
        HeapFree(GetProcessHeap(), 0, Shared);
        return NULL;
    }
    Ps4OglGl3SetKmtDevice(Shared->Gl3State, Shared->KmtDevice);

    ZeroMemory(&Host, sizeof(Host));
    Host.Context = Shared; /* Lets GetKmtDevice work even when no context is current */
    Host.GetKmtDevice = Ps4OglFboHost_GetKmtDevice;
    Host.GetDefaultFb = Ps4OglFboHost_GetDefaultFb;
    Host.GetDefaultDrawFb = Ps4OglFboHost_GetDefaultDrawFb;
    Host.GetFrontDrawFb = Ps4OglFboHost_GetFrontDrawFb;
    Host.GetDefaultDepthStencil = Ps4OglFboHost_GetDefaultDepthStencil;
    Host.GetDefaultColorReadback = Ps4OglFboHost_GetDefaultColorReadback;
    Host.GetFrontColorReadback = Ps4OglFboHost_GetFrontColorReadback;
    Host.FlushDefaultFb = Ps4OglFboHost_FlushDefaultFb;
    Host.MarkDefaultFbHwDirty = Ps4OglFboHost_MarkDefaultFbHwDirty;
    Host.MarkDefaultFbReadUsed = Ps4OglFboHost_MarkDefaultFbReadUsed;
    Host.RecordFence = Ps4OglFboHost_RecordFence;
    Host.GetClearColor = Ps4OglFboHost_GetClearColor;
    Host.GetClearDepthStencil = Ps4OglFboHost_GetClearDepthStencil;
    Host.ClearDefaultDepthStencil = Ps4OglFboHost_ClearDefaultDepthStencil;
    Host.GetViewport = Ps4OglFboHost_GetViewport;
    Host.GetScissor = Ps4OglFboHost_GetScissor;
    Host.GetColorMask = Ps4OglFboHost_GetColorMask;
    Host.GetPboPtr = Ps4OglFboHost_GetPboPtr;
    Host.IsPboBound = Ps4OglFboHost_IsPboBound;
    Host.SetError = Ps4OglFboHost_SetError;
    Host.SatisfyServerSync = Ps4OglFboHost_SatisfyServerSync;
    Host.SubmitQuadEx2 = Ps4OglFboHost_SubmitQuadEx2;
    Host.SubmitConvertQuad = Ps4OglFboHost_SubmitConvertQuad;

    Shared->FboShare = Ps4OglFboCreateShareGroup(&Host);
    if (Shared->FboShare == NULL)
    {
        Ps4OglGl3DestroyState(Shared->Gl3State);
        if (Shared->KmtDevice != NULL)
            Ps4KmtClose(Shared->KmtDevice);
        HeapFree(GetProcessHeap(), 0, Shared);
        return NULL;
    }

    return Shared;
}

static VOID
Ps4OglReleaseSharedState(
    _In_opt_ PPS4OGL_SHARED_STATE Shared)
{
    if (Shared == NULL)
        return;

    if (InterlockedDecrement(&Shared->RefCount) == 0)
    {
        Ps4OglFboDestroyShareGroup(Shared->FboShare);
        Ps4OglGl3DestroyState(Shared->Gl3State);
        if (Shared->KmtDevice != NULL)
        {
            Ps4KmtClose(Shared->KmtDevice);
            Shared->KmtDevice = NULL;
        }
        Shared->Signature = 0;
        HeapFree(GetProcessHeap(), 0, Shared);
    }
}

DHGLRC WINAPI
DrvCreateContext(
    _In_ HDC Hdc)
{
    PPS4OGL_CONTEXT Context;
    PPS4OGL_PENDING_ATTRIBS Pending = NULL;
    INT PixelFormat;
    ULONG Width, Height;

    if (Hdc == NULL)
        return NULL;

    PixelFormat = GetPixelFormat(Hdc);
    if (PixelFormat < 1 || PixelFormat > PS4OGL_PIXEL_FORMAT_COUNT)
        PixelFormat = 1;

    Context = (PPS4OGL_CONTEXT)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Context));
    if (Context == NULL)
        return NULL;

    Context->Hdc = Hdc;
    Context->Hwnd = WindowFromDC(Hdc);
    Context->PixelFormat = PixelFormat;
    Context->DoubleBuffered = (PixelFormat == 1);
    Context->MajorVersion = 2;
    Context->MinorVersion = 1;
    Context->CoreProfile = FALSE;

    if (Ps4OglTlsPendingAttribs != TLS_OUT_OF_INDEXES)
    {
        Pending = (PPS4OGL_PENDING_ATTRIBS)TlsGetValue(Ps4OglTlsPendingAttribs);
        if (Pending != NULL)
        {
            Context->MajorVersion = Pending->MajorVersion;
            Context->MinorVersion = Pending->MinorVersion;
            Context->CoreProfile = Pending->CoreProfile;
            Context->ContextFlags = Pending->Flags;
        }
    }

    Ps4OglGetDrawableSize(Hdc, &Width, &Height);
    Ps4OglNativeInitializeState(&Context->Native, Width, Height);
    Context->Native.Color.DrawBuffer = Context->DoubleBuffered ? GL_BACK : GL_FRONT;

    Context->SharedState = Ps4OglCreateSharedState(Hdc, Context->CoreProfile);
    if (Context->SharedState == NULL)
        goto Failure;
    Context->KmtDevice = Context->SharedState->KmtDevice;
    Context->GpuInfo = Context->SharedState->GpuInfo;
    Context->HasHwGfx3d = Context->SharedState->HasHwGfx3d;
    Context->Gl3State = Context->SharedState->Gl3State;
    Context->FboState = Ps4OglFboCreateState(Context->SharedState->FboShare,
                                             Context->CoreProfile, Context->DoubleBuffered);
    if (Context->FboState == NULL)
        goto Failure;
    Context->Gl3Input = Ps4OglGl3CreateInputState();
    if (Context->Gl3Input == NULL)
        goto Failure;

    if (!Ps4OglResizeBackBuffer(Context, Width, Height))
        goto Failure;

    Context->Signature = PS4OGL_CONTEXT_SIGNATURE;
    Context->ClearColorArgb = 0xFF000000u;
    Context->CurrentColorArgb = 0xFFFFFFFFu;
    Context->BufferMode = Context->DoubleBuffered ? GL_BACK : GL_FRONT;
    Ps4OglRegisterContext(Context);
    Ps4UmdStatsInitialize();
    return (DHGLRC)Context;

Failure:
    Ps4OglDestroyTargetBo(Context);
    Ps4OglDestroyVertexUploadBo(Context);
    Context->KmtDevice = NULL;
    Context->HasHwGfx3d = FALSE;
    Ps4OglGl3DestroyInputState(Context->Gl3State, Context->Gl3Input);
    Ps4OglFboDestroyState(Context->FboState);
    Ps4OglReleaseSharedState(Context->SharedState);
    Ps4OglNativeDestroyState(&Context->Native);
    if (Context->BackBuffer != NULL)
        HeapFree(GetProcessHeap(), 0, Context->BackBuffer);
    if (Context->HwReadbackBuf != NULL)
        HeapFree(GetProcessHeap(), 0, Context->HwReadbackBuf);
    if (Context->HwVerts != NULL)
        HeapFree(GetProcessHeap(), 0, Context->HwVerts);
    HeapFree(GetProcessHeap(), 0, Context);
    return NULL;
}

DHGLRC WINAPI
DrvCreateLayerContext(
    _In_ HDC Hdc,
    _In_ INT LayerPlane)
{
    if (LayerPlane != 0)
        return NULL;
    return DrvCreateContext(Hdc);
}

BOOL WINAPI
DrvDeleteContext(
    _In_ DHGLRC ContextHandle)
{
    PPS4OGL_CONTEXT Context = Ps4OglValidateContext(ContextHandle);
    if (Context == NULL)
        return FALSE;

    Ps4OglUnregisterContext(Context);

    if (Ps4OglCurrentContext() == Context)
    {
        Ps4OglSetCurrentContextPtr(NULL);
    }

    /* Free per-context BOs while SharedState->KmtDevice is still alive. */
    Ps4OglDestroyAllBuiltinProgs(Context);
    Ps4OglDestroyTargetBo(Context);
    Ps4OglDestroyVertexUploadBo(Context);
    Context->KmtDevice = NULL;
    Context->HasHwGfx3d = FALSE;

    Ps4OglGl3DestroyInputState(Context->Gl3State, Context->Gl3Input);
    Ps4OglFboDestroyState(Context->FboState);
    Ps4OglReleaseSharedState(Context->SharedState);
    Context->SharedState = NULL;
    Context->Gl3State = NULL;
    Context->FboState = NULL;

    Ps4OglNativeDestroyState(&Context->Native);
    if (Context->BackBuffer != NULL)
        HeapFree(GetProcessHeap(), 0, Context->BackBuffer);
    if (Context->FrontColorPixels != NULL)
        HeapFree(GetProcessHeap(), 0, Context->FrontColorPixels);
    if (Context->HwReadbackBuf != NULL)
        HeapFree(GetProcessHeap(), 0, Context->HwReadbackBuf);
    if (Context->HwVerts != NULL)
        HeapFree(GetProcessHeap(), 0, Context->HwVerts);

    Context->Signature = 0;
    HeapFree(GetProcessHeap(), 0, Context);
    return TRUE;
}

BOOL WINAPI
DrvDescribeLayerPlane(
    _In_ HDC Hdc,
    _In_ INT PixelFormat,
    _In_ INT LayerPlane,
    _In_ UINT Bytes,
    _Out_writes_bytes_(Bytes) LPLAYERPLANEDESCRIPTOR Descriptor)
{
    UNREFERENCED_PARAMETER(Hdc);
    UNREFERENCED_PARAMETER(PixelFormat);
    UNREFERENCED_PARAMETER(LayerPlane);
    UNREFERENCED_PARAMETER(Bytes);
    UNREFERENCED_PARAMETER(Descriptor);
    return FALSE;
}

LONG WINAPI
DrvDescribePixelFormat(
    _In_ HDC Hdc,
    _In_ INT PixelFormat,
    _In_ ULONG Bytes,
    _Out_writes_bytes_opt_(Bytes) PIXELFORMATDESCRIPTOR *Descriptor)
{
    UNREFERENCED_PARAMETER(Hdc);

    if (Descriptor == NULL || Bytes == 0)
        return PS4OGL_PIXEL_FORMAT_COUNT;

    if (Bytes < sizeof(PIXELFORMATDESCRIPTOR) ||
        PixelFormat < 1 || PixelFormat > PS4OGL_PIXEL_FORMAT_COUNT)
    {
        return 0;
    }

    ZeroMemory(Descriptor, sizeof(*Descriptor));
    Descriptor->nSize = sizeof(*Descriptor);
    Descriptor->nVersion = 1;
    Descriptor->dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_SWAP_COPY;
    if (PixelFormat == 1)
        Descriptor->dwFlags |= PFD_DOUBLEBUFFER;
    Descriptor->iPixelType = PFD_TYPE_RGBA;
    Descriptor->cColorBits = 32;
    Descriptor->cRedBits = 8;
    Descriptor->cRedShift = 16;
    Descriptor->cGreenBits = 8;
    Descriptor->cGreenShift = 8;
    Descriptor->cBlueBits = 8;
    Descriptor->cBlueShift = 0;
    Descriptor->cAlphaBits = 8;
    Descriptor->cAlphaShift = 24;
    Descriptor->cDepthBits = 24;
    Descriptor->cStencilBits = 8;
    Descriptor->iLayerType = PFD_MAIN_PLANE;

    return PS4OGL_PIXEL_FORMAT_COUNT;
}

INT WINAPI
DrvGetLayerPaletteEntries(
    _In_ HDC Hdc,
    _In_ INT LayerPlane,
    _In_ INT Start,
    _In_ INT Count,
    _Out_writes_(Count) COLORREF *Colors)
{
    UNREFERENCED_PARAMETER(Hdc);
    UNREFERENCED_PARAMETER(LayerPlane);
    UNREFERENCED_PARAMETER(Start);
    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Colors);
    return 0;
}

PROC WINAPI
DrvGetProcAddress(
    _In_ LPCSTR ProcName)
{
    PROC Proc;

    if (ProcName == NULL)
        return NULL;

    if (strcmp(ProcName, "wglGetExtensionsStringARB") == 0)
        return (PROC)Ps4OglWglGetExtensionsStringARB;
    if (strcmp(ProcName, "wglGetExtensionsStringEXT") == 0)
        return (PROC)Ps4OglWglGetExtensionsStringEXT;
    if (strcmp(ProcName, "wglCreateContextAttribsARB") == 0)
        return (PROC)Ps4OglWglCreateContextAttribsARB;
    if (strcmp(ProcName, "wglGetPixelFormatAttribivARB") == 0)
        return (PROC)Ps4OglWglGetPixelFormatAttribivARB;
    if (strcmp(ProcName, "wglGetPixelFormatAttribfvARB") == 0)
        return (PROC)Ps4OglWglGetPixelFormatAttribfvARB;
    if (strcmp(ProcName, "wglChoosePixelFormatARB") == 0)
        return (PROC)Ps4OglWglChoosePixelFormatARB;
    if (strcmp(ProcName, "wglMakeContextCurrentARB") == 0)
        return (PROC)Ps4OglWglMakeContextCurrentARB;
    if (strcmp(ProcName, "wglGetCurrentReadDCARB") == 0)
        return (PROC)Ps4OglWglGetCurrentReadDCARB;
    if (strcmp(ProcName, "wglCreatePbufferARB") == 0)
        return (PROC)Ps4OglWglCreatePbufferARB;
    if (strcmp(ProcName, "wglGetPbufferDCARB") == 0)
        return (PROC)Ps4OglWglGetPbufferDCARB;
    if (strcmp(ProcName, "wglReleasePbufferDCARB") == 0)
        return (PROC)Ps4OglWglReleasePbufferDCARB;
    if (strcmp(ProcName, "wglDestroyPbufferARB") == 0)
        return (PROC)Ps4OglWglDestroyPbufferARB;
    if (strcmp(ProcName, "wglQueryPbufferARB") == 0)
        return (PROC)Ps4OglWglQueryPbufferARB;
    if (strcmp(ProcName, "wglSwapIntervalEXT") == 0)
        return (PROC)Ps4OglWglSwapIntervalEXT;
    if (strcmp(ProcName, "wglGetSwapIntervalEXT") == 0)
        return (PROC)Ps4OglWglGetSwapIntervalEXT;
    if (strcmp(ProcName, "glMultiDrawArrays") == 0)
        return (PROC)Ps4OglApiMultiDrawArrays;
    if (strcmp(ProcName, "glMultiDrawElements") == 0)
        return (PROC)Ps4OglApiMultiDrawElements;

    Proc = Ps4OglGl3GetProcAddress(ProcName);
    if (Proc != NULL)
        return Proc;

    Proc = Ps4OglFboGetProcAddress(ProcName);
    if (Proc != NULL)
        return Proc;

    return NULL;
}

BOOL WINAPI
DrvRealizeLayerPalette(
    _In_ HDC Hdc,
    _In_ INT LayerPlane,
    _In_ BOOL Realize)
{
    UNREFERENCED_PARAMETER(Hdc);
    UNREFERENCED_PARAMETER(Realize);
    return LayerPlane == 0;
}

BOOL WINAPI
DrvReleaseContext(
    _In_ DHGLRC ContextHandle)
{
    PPS4OGL_CONTEXT Context = Ps4OglValidateContext(ContextHandle);
    if (Context == NULL)
        return FALSE;

    Ps4OglFlushHwBatch(Context, TRUE);
    if (Ps4OglCurrentContext() == Context)
    {
        Ps4OglSetCurrentContextPtr(NULL);
    }
    return TRUE;
}

const VOID *WINAPI
DrvSetContext(
    _In_ HDC Hdc,
    _In_ DHGLRC ContextHandle,
    _In_ PVOID SetProcTable)
{
    PPS4OGL_CONTEXT Context = Ps4OglValidateContext(ContextHandle);

    UNREFERENCED_PARAMETER(SetProcTable);
    if (Context == NULL || Hdc == NULL)
        return NULL;

    if (Context->Hdc != Hdc)
    {
        HWND NewHwnd = WindowFromDC(Hdc);
        Ps4OglFlushHwBatch(Context, TRUE);
        if (Ps4OglContextListLockInit)
            EnterCriticalSection(&Ps4OglContextListLock);
        Context->Hdc = Hdc;
        Context->ReadHdc = Hdc;
        Context->Hwnd = NewHwnd;
        Context->CachedVisValid = FALSE;
        Context->CachedDrawableValid = FALSE;
        if (Ps4OglContextListLockInit)
            LeaveCriticalSection(&Ps4OglContextListLock);
    }

    if (!Ps4OglRefreshDrawableForHdc(Context, Context->Hdc))
        return NULL;

    Ps4OglSetCurrentContextPtr(Context);
    if (Context->Native.Viewport.Width == 0 &&
        Context->Native.Viewport.Height == 0)
    {
        Context->Native.Viewport.X = 0;
        Context->Native.Viewport.Y = 0;
        Context->Native.Viewport.Width = (GLsizei)Context->Width;
        Context->Native.Viewport.Height = (GLsizei)Context->Height;
    }

    return Context->CoreProfile ? &Ps4OglCoreProcTable : &Ps4OglProcTable;
}

INT WINAPI
DrvSetLayerPaletteEntries(
    _In_ HDC Hdc,
    _In_ INT LayerPlane,
    _In_ INT Start,
    _In_ INT Count,
    _In_reads_(Count) const COLORREF *Colors)
{
    UNREFERENCED_PARAMETER(Hdc);
    UNREFERENCED_PARAMETER(LayerPlane);
    UNREFERENCED_PARAMETER(Start);
    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Colors);
    return 0;
}

BOOL WINAPI
DrvSetPixelFormat(
    _In_ HDC Hdc,
    _In_ INT PixelFormat)
{
    return Hdc != NULL &&
           PixelFormat >= 1 &&
           PixelFormat <= PS4OGL_PIXEL_FORMAT_COUNT;
}

BOOL WINAPI
DrvShareLists(
    _In_ DHGLRC SourceHandle,
    _In_ DHGLRC DestinationHandle)
{
    PPS4OGL_CONTEXT Src = Ps4OglValidateContext(SourceHandle);
    PPS4OGL_CONTEXT Dst = Ps4OglValidateContext(DestinationHandle);
    PPS4OGL_SHARED_STATE OldDstShared = NULL;

    if (Src == NULL || Dst == NULL)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    if (Src == Dst)
        return TRUE;

    if (Ps4OglContextListLockInit)
        EnterCriticalSection(&Ps4OglContextListLock);

    if (Src->SharedState != NULL && Dst->SharedState != Src->SharedState)
    {
        if (Ps4OglFboHasObjectReferences(Dst->FboState) ||
            Ps4OglGl3HasOcclusionWork(Dst->Gl3Input))
        {
            if (Ps4OglContextListLockInit)
                LeaveCriticalSection(&Ps4OglContextListLock);
            SetLastError(ERROR_INVALID_OPERATION);
            return FALSE;
        }
        /* Flush & free Dst's per-context BOs on its old KMT device before switching. */
        if (Dst->HwRenderedToBo)
        {
            Ps4OglReadbackBoToBackBuffer(Dst);
            Dst->SwDirty = TRUE;
            Dst->HwRenderedToBo = FALSE;
        }
        Ps4OglDestroyTargetBo(Dst);
        Ps4OglDestroyVertexUploadBo(Dst);
        Dst->LastHwFence = 0ULL;
        Dst->LastGlSdmaFence = 0ULL;

        Ps4OglGl3UnbindProgram(Dst->Gl3State, Dst->Gl3Input);
        Ps4OglGl3UnbindSamplers(Dst->Gl3Input);
        InterlockedIncrement(&Src->SharedState->RefCount);
        OldDstShared = Dst->SharedState;
        Dst->SharedState = Src->SharedState;
        Dst->KmtDevice = Src->SharedState->KmtDevice;
        Dst->GpuInfo = Src->SharedState->GpuInfo;
        Dst->HasHwGfx3d = Src->SharedState->HasHwGfx3d;
        Dst->Gl3State = Src->SharedState->Gl3State;
        Ps4OglFboChangeShareGroup(Dst->FboState, Src->SharedState->FboShare);
    }

    if (Ps4OglContextListLockInit)
        LeaveCriticalSection(&Ps4OglContextListLock);

    if (OldDstShared != NULL)
        Ps4OglReleaseSharedState(OldDstShared);

    return TRUE;
}

BOOL WINAPI
DrvSwapBuffers(
    _In_ HDC Hdc)
{
    PPS4OGL_CONTEXT Context;
    LONGLONG Started;
    BOOL Result;

    if (Hdc == NULL)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }

    Context = Ps4OglFindContextForSwap(Hdc);
    if (Context == NULL)
        return TRUE;

    Started = Ps4UmdStatsLockBegin();
    Result = Ps4OglPresent(Context, Hdc);
    Ps4UmdStatsTimeEnd(PS4_UMD_STAT_PRESENT_MICROSECONDS, Started);
    Ps4UmdStatsPresent("opengl");
    return Result;
}

BOOL WINAPI
DrvSwapLayerBuffers(
    _In_ HDC Hdc,
    _In_ UINT Planes)
{
    if (Planes != 0 && (Planes & WGL_SWAP_MAIN_PLANE) == 0)
        return FALSE;
    return DrvSwapBuffers(Hdc);
}
