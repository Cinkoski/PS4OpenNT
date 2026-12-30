/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     OpenGL 3.3 Core/Compatibility state, VAO/VBO/GLSL support.
 */

#ifndef PS4OGL_GL3_H
#define PS4OGL_GL3_H

#include <windef.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <ps4/ps4gpu_uapi.h>
#include "ps4ogl_fbo.h"
#include "ps4ogl_native.h"

/* WGL_ARB_create_context / WGL_ARB_create_context_profile constants */
#ifndef WGL_CONTEXT_MAJOR_VERSION_ARB
#define WGL_CONTEXT_MAJOR_VERSION_ARB             0x2091
#endif
#ifndef WGL_CONTEXT_MINOR_VERSION_ARB
#define WGL_CONTEXT_MINOR_VERSION_ARB             0x2092
#endif
#ifndef WGL_CONTEXT_LAYER_PLANE_ARB
#define WGL_CONTEXT_LAYER_PLANE_ARB               0x2093
#endif
#ifndef WGL_CONTEXT_FLAGS_ARB
#define WGL_CONTEXT_FLAGS_ARB                     0x2094
#endif
#ifndef WGL_CONTEXT_PROFILE_MASK_ARB
#define WGL_CONTEXT_PROFILE_MASK_ARB              0x9126
#endif
#ifndef WGL_CONTEXT_DEBUG_BIT_ARB
#define WGL_CONTEXT_DEBUG_BIT_ARB                 0x0001
#endif
#ifndef WGL_CONTEXT_FORWARD_COMPATIBLE_BIT_ARB
#define WGL_CONTEXT_FORWARD_COMPATIBLE_BIT_ARB    0x0002
#endif
#ifndef WGL_CONTEXT_CORE_PROFILE_BIT_ARB
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB          0x00000001
#endif
#ifndef WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB
#define WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB 0x00000002
#endif
#ifndef ERROR_INVALID_VERSION_ARB
#define ERROR_INVALID_VERSION_ARB                 0x2095
#endif
#ifndef ERROR_INVALID_PROFILE_ARB
#define ERROR_INVALID_PROFILE_ARB                 0x2096
#endif

/* OpenGL 2.0 / 3.3 Core Profile constants */
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER                           0x8892
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER
#define GL_ELEMENT_ARRAY_BUFFER                   0x8893
#endif
#ifndef GL_ARRAY_BUFFER_BINDING
#define GL_ARRAY_BUFFER_BINDING                   0x8894
#endif
#ifndef GL_ELEMENT_ARRAY_BUFFER_BINDING
#define GL_ELEMENT_ARRAY_BUFFER_BINDING           0x8895
#endif
#ifndef GL_STREAM_DRAW
#define GL_STREAM_DRAW                            0x88E0
#endif
#ifndef GL_STREAM_READ
#define GL_STREAM_READ                            0x88E1
#endif
#ifndef GL_STREAM_COPY
#define GL_STREAM_COPY                            0x88E2
#endif
#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW                            0x88E4
#endif
#ifndef GL_STATIC_READ
#define GL_STATIC_READ                            0x88E5
#endif
#ifndef GL_STATIC_COPY
#define GL_STATIC_COPY                            0x88E6
#endif
#ifndef GL_DYNAMIC_DRAW
#define GL_DYNAMIC_DRAW                           0x88E8
#endif
#ifndef GL_DYNAMIC_READ
#define GL_DYNAMIC_READ                           0x88E9
#endif
#ifndef GL_DYNAMIC_COPY
#define GL_DYNAMIC_COPY                           0x88EA
#endif
#ifndef GL_BUFFER_SIZE
#define GL_BUFFER_SIZE                            0x8764
#endif
#ifndef GL_BUFFER_USAGE
#define GL_BUFFER_USAGE                           0x8765
#endif
#ifndef GL_VERTEX_ARRAY_BINDING
#define GL_VERTEX_ARRAY_BINDING                   0x85B5
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER                        0x8B30
#endif
#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER                          0x8B31
#endif
#ifndef GL_SHADER_TYPE
#define GL_SHADER_TYPE                            0x8B4F
#endif
#ifndef GL_DELETE_STATUS
#define GL_DELETE_STATUS                          0x8B80
#endif
#ifndef GL_COMPILE_STATUS
#define GL_COMPILE_STATUS                         0x8B81
#endif
#ifndef GL_LINK_STATUS
#define GL_LINK_STATUS                            0x8B82
#endif
#ifndef GL_VALIDATE_STATUS
#define GL_VALIDATE_STATUS                        0x8B83
#endif
#ifndef GL_INFO_LOG_LENGTH
#define GL_INFO_LOG_LENGTH                        0x8B84
#endif
#ifndef GL_ATTACHED_SHADERS
#define GL_ATTACHED_SHADERS                       0x8B85
#endif
#ifndef GL_ACTIVE_UNIFORMS
#define GL_ACTIVE_UNIFORMS                        0x8B86
#endif
#ifndef GL_ACTIVE_UNIFORM_MAX_LENGTH
#define GL_ACTIVE_UNIFORM_MAX_LENGTH              0x8B87
#endif
#ifndef GL_ACTIVE_ATTRIBUTES
#define GL_ACTIVE_ATTRIBUTES                      0x8B89
#endif
#ifndef GL_ACTIVE_ATTRIBUTE_MAX_LENGTH
#define GL_ACTIVE_ATTRIBUTE_MAX_LENGTH            0x8B8A
#endif
#ifndef GL_SHADING_LANGUAGE_VERSION
#define GL_SHADING_LANGUAGE_VERSION               0x8B8C
#endif
#ifndef GL_CURRENT_PROGRAM
#define GL_CURRENT_PROGRAM                        0x8B8D
#endif
#ifndef GL_MAJOR_VERSION
#define GL_MAJOR_VERSION                          0x821B
#endif
#ifndef GL_MINOR_VERSION
#define GL_MINOR_VERSION                          0x821C
#endif
#ifndef GL_NUM_EXTENSIONS
#define GL_NUM_EXTENSIONS                         0x821D
#endif
#ifndef GL_CONTEXT_FLAGS
#define GL_CONTEXT_FLAGS                          0x821E
#endif
#ifndef GL_CONTEXT_PROFILE_MASK
#define GL_CONTEXT_PROFILE_MASK                   0x9126
#endif
#ifndef GL_CONTEXT_CORE_PROFILE_BIT
#define GL_CONTEXT_CORE_PROFILE_BIT               0x00000001
#endif
#ifndef GL_CONTEXT_COMPATIBILITY_PROFILE_BIT
#define GL_CONTEXT_COMPATIBILITY_PROFILE_BIT      0x00000002
#endif
#ifndef GL_MAX_VERTEX_ATTRIBS
#define GL_MAX_VERTEX_ATTRIBS                     0x8869
#endif
#ifndef GL_MAX_TEXTURE_IMAGE_UNITS
#define GL_MAX_TEXTURE_IMAGE_UNITS                0x8872
#endif
#ifndef GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS
#define GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS       0x8B4D
#endif
#ifndef GL_MAX_VARYING_COMPONENTS
#define GL_MAX_VARYING_COMPONENTS                 0x8B4B
#endif
#ifndef GL_MAX_COLOR_ATTACHMENTS
#define GL_MAX_COLOR_ATTACHMENTS                  0x8CDF
#endif
#ifndef GL_MAX_DRAW_BUFFERS
#define GL_MAX_DRAW_BUFFERS                       0x8824
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0                               0x84C0
#endif
#ifndef GL_ACTIVE_TEXTURE
#define GL_ACTIVE_TEXTURE                         0x84E0
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_ENABLED
#define GL_VERTEX_ATTRIB_ARRAY_ENABLED            0x8622
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_SIZE
#define GL_VERTEX_ATTRIB_ARRAY_SIZE               0x8623
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_STRIDE
#define GL_VERTEX_ATTRIB_ARRAY_STRIDE             0x8624
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_TYPE
#define GL_VERTEX_ATTRIB_ARRAY_TYPE               0x8625
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_NORMALIZED
#define GL_VERTEX_ATTRIB_ARRAY_NORMALIZED         0x886A
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING
#define GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING     0x889F
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_POINTER
#define GL_VERTEX_ATTRIB_ARRAY_POINTER            0x8645
#endif

typedef struct _PS4OGL_GL3_STATE *PPS4OGL_GL3_STATE;
typedef struct _PS4OGL_GL3_INPUT_STATE PS4OGL_GL3_INPUT_STATE, *PPS4OGL_GL3_INPUT_STATE;

BOOL Ps4OglGl3AcquireTextureBuffer(GLuint Name, struct _PS4OGL_GL3_BUFFER **Out);
VOID Ps4OglGl3RetainTextureBuffer(struct _PS4OGL_GL3_BUFFER *Buffer);
VOID Ps4OglGl3ReleaseTextureBuffer(struct _PS4OGL_GL3_BUFFER *Buffer);
BOOL Ps4OglGl3CaptureClientArrayBuffer(
    _In_opt_ const GLvoid *Pointer,
    _Out_ struct _PS4OGL_GL3_BUFFER **Buffer,
    _Out_ SIZE_T *Offset);
BOOL Ps4OglGl3ResolveClientArray(
    _In_ const PS4OGL_NATIVE_CLIENT_ARRAY *Array,
    _In_ SIZE_T ComponentBytes,
    _Out_ const UCHAR **Base,
    _Out_ SIZE_T *MaxIndex);
BOOL Ps4OglGl3ResolveElementArray(
    _In_opt_ const GLvoid *Pointer,
    _In_ GLsizei Count,
    _In_ GLenum Type,
    _Out_ const UCHAR **Base,
    _Out_ SIZE_T *ByteCount);
const UCHAR *Ps4OglGl3GetTextureBufferData(
    const struct _PS4OGL_GL3_BUFFER *Buffer, SIZE_T *Size, BOOL *Mapped, GLuint *Name);

/* Host callbacks implemented in ps4ogl.c */
PPS4OGL_GL3_STATE Ps4OglGetCurrentGl3State(VOID);
PPS4OGL_GL3_INPUT_STATE Ps4OglGetCurrentGl3InputState(VOID);
PPS4OGL_GL3_INPUT_STATE Ps4OglGl3CreateInputState(VOID);
VOID Ps4OglGl3DestroyInputState(
    _In_opt_ PPS4OGL_GL3_STATE State,
    _In_opt_ PPS4OGL_GL3_INPUT_STATE Input);
ULONG Ps4OglGetDrawBufferColorMask(GLuint Index);
VOID Ps4OglSetDrawBufferColorMask(GLuint Index, GLboolean Red, GLboolean Green, GLboolean Blue, GLboolean Alpha);
BOOL Ps4OglIsDrawBufferBlendEnabled(GLuint Index);
VOID Ps4OglSetDrawBufferBlendEnable(GLuint Index, BOOL Enable);
BOOL Ps4OglIsCurrentCoreProfile(VOID);
INT Ps4OglGetCurrentContextFlags(VOID);
VOID Ps4OglGetCurrentProfile(
    _Out_ INT *MajorVersion,
    _Out_ INT *MinorVersion,
    _Out_ BOOL *CoreProfile);
LPCSTR Ps4OglGetExtensionNameByIndex(
    _In_ GLuint Index);
PPS4GPU_VERTEX Ps4OglBeginClipVertices(
    _In_ ULONG VertexCount);
BOOL Ps4OglCommitClipVertices(
    _In_ ULONG VertexCount);
PPS4GPU_VERTEX Ps4OglBeginClipVerticesEx(
    _In_ ULONG VertexCount,
    _In_reads_opt_(16) const GLfloat *MvpMatrix,
    _Out_ BOOL *OutGpuMvpActive);
BOOL Ps4OglCommitClipVerticesEx(
    _In_ ULONG VertexCount);
BOOL Ps4OglSubmitGl3ClipTriangles(
    _In_reads_(VertexCount) const PS4GPU_VERTEX *Vertices,
    _In_ ULONG VertexCount);
typedef struct _PS4OGL_GL3_DRAW_EX_TOKEN
{
    PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2 Req;
    BOOL      Active;
    BOOL      NoOp;
    BOOL      DstIsDefaultFb;
    BOOL      HasTex;
    BOOL      IsStrip;
    ULONG     TextureUnit;
    ULONG     UploadOffset;
    ULONG     ReservedBytes;
    ULONG     ReservedVerts;
    BOOL      NeedFboClear;
    ULONG     FboClearArgb;
} PS4OGL_GL3_DRAW_EX_TOKEN, *PPS4OGL_GL3_DRAW_EX_TOKEN;

PPS4GPU_VERTEX Ps4OglBeginGl3DrawEx(
    _In_ ULONG VertexCount,
    _In_opt_ const GLfloat *MvpMatrix,
    _In_ BOOL Textured,
    _In_ ULONG TextureUnit,
    _In_ ULONG ExtraFlags,
    _Out_ PPS4OGL_GL3_DRAW_EX_TOKEN OutToken);
BOOL Ps4OglCommitGl3DrawEx(
    _Inout_ PPS4OGL_GL3_DRAW_EX_TOKEN Token,
    _In_ ULONG ActualVertexCount);
BOOL Ps4OglSubmitGl3DrawEx(
    _In_reads_(VertexCount) const PS4GPU_VERTEX *Vertices,
    _In_ ULONG VertexCount,
    _In_opt_ const GLfloat *MvpMatrix,
    _In_ BOOL Textured,
    _In_ ULONG TextureUnit,
    _In_ ULONG ExtraFlags);
BOOL Ps4OglDefaultFbNeedsDrawEx(VOID);
VOID Ps4OglOnActiveTextureUnitChanged(
    _In_ ULONG TextureUnit);
VOID Ps4OglFlushHwForSync(
    _In_ BOOL WaitIdle);

typedef struct _PS4OGL_SYNC_POINT
{
    ULONGLONG GfxFence;
    ULONGLONG SdmaFence;
} PS4OGL_SYNC_POINT;

VOID Ps4OglCaptureSyncPoint(_Out_ PS4OGL_SYNC_POINT *Point);
GLenum Ps4OglWaitSyncPoint(
    _In_ const PS4OGL_SYNC_POINT *Point,
    _In_ GLuint64 TimeoutNs);
BOOL Ps4OglQueueSyncPoint(
    _In_ const PS4OGL_SYNC_POINT *Point);
BOOL Ps4OglGetPrimitiveRestartIndex(_Out_ GLuint *Index);
VOID Ps4OglSetPrimitiveRestartIndex(_In_ GLuint Index);
BOOL Ps4OglValidateMultiDraw(
    GLsizei DrawCount, const GLsizei *Count, const GLvoid *Ranges, LPCSTR Where);

struct _GLSL_GCN_STAGE_OUT;

typedef struct _PS4OGL_PROG_DRAW_DESC
{
    ULONG ShaderBoHandle;
    ULONG VsCodeOffset;
    ULONG VsCodeBytes;
    ULONG VsPgmRsrc1;
    ULONG VsPgmRsrc2;
    ULONG PsCodeOffset;
    ULONG PsCodeBytes;
    ULONG PsPgmRsrc1;
    ULONG PsPgmRsrc2;
    ULONG PsInputEna;
    ULONG ParamCount;
    ULONG PsInputCntl[PS4_3D_MAX_INTERP_PARAMS];
    BOOL  PsUsesKill;
    BOOL  PsUsesDepthOut;
    ULONG PsColorExportMask;
    ULONG PsBlendCodeOffset;
    const struct _GLSL_GCN_STAGE_OUT *PsBlend;
    BOOL  VsUsesInstancing;
    BOOL  TrackOcclusion;
    BOOL  ProvokingVertexLast;

    ULONG Topology;
    const VOID *VertexData;
    ULONG VertexBytes;
    ULONG VertexStride;
    ULONG VertexCount;
    ULONG StartVertex;
    const VOID *IndexData;
    ULONG IndexCount;
    BOOL  Index32Bit;
    LONG  BaseVertex;
    ULONG InstanceCount;
    ULONG StartInstance;

    const VOID *Cb0Data;
    ULONG Cb0Bytes;
    ULONG FragCoordParamsOffset;
    const VOID *UboData[3];
    ULONG UboBytes[3];
    ULONG VsCbMask;
    ULONG PsCbMask;

    ULONG DrawSrvMask;
    ULONG SamplerTexUnit[PS4_3D_MAX_PS_SRVS];
    UCHAR DrawSamplerIndex[PS4_3D_MAX_PS_SRVS];
    GLenum SamplerTarget[PS4_3D_MAX_PS_SRVS];
    BOOL  HasSamplerOverride[PS4_3D_MAX_PS_SRVS];
    PS4OGL_HW_SAMPLER_DESC SamplerOverride[PS4_3D_MAX_PS_SRVS];

    BOOL    HasGl3Blend;
    GLenum  BlendEqRgb;
    GLenum  BlendEqAlpha;
    GLenum  BlendSrcRgb;
    GLenum  BlendDstRgb;
    GLenum  BlendSrcAlpha;
    GLenum  BlendDstAlpha;
    GLfloat BlendColor[4];
} PS4OGL_PROG_DRAW_DESC, *PPS4OGL_PROG_DRAW_DESC;

typedef struct _PS4OGL_GL3_BLEND_DESC
{
    GLenum  BlendEqRgb;
    GLenum  BlendEqAlpha;
    GLenum  BlendSrcRgb;
    GLenum  BlendDstRgb;
    GLenum  BlendSrcAlpha;
    GLenum  BlendDstAlpha;
    GLfloat BlendColor[4];
} PS4OGL_GL3_BLEND_DESC, *PPS4OGL_GL3_BLEND_DESC;

PVOID Ps4OglGetCurrentKmtDevice(VOID);
PPS4KMT_DEVICE Ps4OglGetOcclusionDevice(VOID);
BOOL Ps4OglSupportsProvokingVertex(VOID);
BOOL Ps4OglSupportsMrt(VOID);
BOOL Ps4OglGl3HasOcclusionWork(_In_opt_ const PS4OGL_GL3_INPUT_STATE *Input);
BOOL Ps4OglGl3OcclusionActive(_In_opt_ const PS4OGL_GL3_INPUT_STATE *Input);
BOOL Ps4OglGl3SkipConditionalDraw(_In_opt_ const PS4OGL_GL3_INPUT_STATE *Input);
VOID Ps4OglGl3PrepareOcclusionDraw(_Inout_ PPS4GPU_ESCAPE_GFX3D_PROG_DRAW Request);
VOID Ps4OglGl3RecordOcclusionFence(_In_ ULONGLONG Fence);
BOOL Ps4OglCreateShaderBo(
    _In_reads_bytes_(VsBytes) const VOID *VsCode,
    _In_ ULONG VsBytes,
    _In_reads_bytes_(PsBytes) const VOID *PsCode,
    _In_ ULONG PsBytes,
    _In_ const struct _GLSL_GCN_STAGE_OUT *PsBlend,
    _Out_ PULONG OutBoHandle,
    _Out_ PULONG OutPsOffset,
    _Out_ PULONG OutPsBlendOffset);
VOID Ps4OglDestroyShaderBo(
    _In_opt_ PVOID KmtDeviceOpaque,
    _In_ ULONG BoHandle);
/* Opt-in counters of program draws, see <ps4/ps4_umd_stats.h>. */
LONGLONG Ps4OglStatsDrawBegin(VOID);
VOID Ps4OglStatsDrawEnd(_In_ LONGLONG Started);

BOOL Ps4OglSubmitGl3ProgDraw(
    _In_ const PS4OGL_PROG_DRAW_DESC *Desc);
BOOL Ps4OglSubmitBuiltinColorDraw(
    _In_ ULONG Topology,
    _In_opt_ const GLfloat *MvpMatrix,
    _In_reads_bytes_(VertexCount * 32u) const VOID *VertexData32,
    _In_ ULONG VertexCount,
    _In_opt_ const PS4OGL_GL3_BLEND_DESC *OptBlend);
BOOL Ps4OglSubmitBuiltinTexDraw(
    _In_ ULONG Topology,
    _In_opt_ const GLfloat *MvpMatrix,
    _In_ ULONG TextureUnit,
    _In_reads_bytes_(VertexCount * 48u) const VOID *VertexData48,
    _In_ ULONG VertexCount,
    _In_opt_ const PS4OGL_GL3_BLEND_DESC *OptBlend);

/* GL 3.3 state lifecycle and dispatch implemented in ps4ogl_gl3.c */
PPS4OGL_GL3_STATE Ps4OglGl3CreateState(
    _In_ BOOL CoreProfile);
VOID Ps4OglGl3SetKmtDevice(
    _In_opt_ PPS4OGL_GL3_STATE State,
    _In_opt_ PVOID KmtDeviceOpaque);
VOID Ps4OglGl3DestroyState(
    _In_opt_ PPS4OGL_GL3_STATE State);
PROC Ps4OglGl3GetProcAddress(
    _In_ LPCSTR ProcName);
VOID Ps4OglGl3UnbindProgram(
    _In_opt_ PPS4OGL_GL3_STATE State,
    _In_opt_ PPS4OGL_GL3_INPUT_STATE Input);
VOID Ps4OglGl3UnbindSamplers(_Inout_ PPS4OGL_GL3_INPUT_STATE Input);
BOOL Ps4OglGl3IsPboBound(
    _In_opt_ PPS4OGL_GL3_INPUT_STATE Input,
    _In_ BOOL IsUnpack);
UCHAR *Ps4OglGl3GetPboPtr(
    _In_opt_ PPS4OGL_GL3_INPUT_STATE Input,
    _In_ BOOL IsUnpack,
    _In_ SIZE_T Offset,
    _In_ SIZE_T Size);
BOOL Ps4OglGl3HandleDrawArrays(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Mode,
    _In_ GLint First,
    _In_ GLsizei Count);
BOOL Ps4OglGl3HandleDrawElements(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Mode,
    _In_ GLsizei Count,
    _In_ GLenum Type,
    _In_ const GLvoid *IndexPtr);
BOOL Ps4OglGl3HandleGetIntegerv(
    _In_ PPS4OGL_GL3_STATE State,
    _In_ GLenum Pname,
    _Out_ GLint *Params);
BOOL Ps4OglGl3HandleBlendFunc(PPS4OGL_GL3_STATE State, GLenum Src, GLenum Dst);
BOOL Ps4OglGl3GetBlendColor(PPS4OGL_GL3_STATE State, GLfloat Color[4]);

#endif /* PS4OGL_GL3_H */
