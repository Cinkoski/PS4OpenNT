/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Mesa-independent OpenGL 1.x compatibility state.
 */

#ifndef PS4OGL_NATIVE_H
#define PS4OGL_NATIVE_H

#include <windef.h>
#include <GL/gl.h>
#include <ps4/ps4gpu_uapi.h>

#define PS4OGL_NATIVE_MODELVIEW_STACK 32u
#define PS4OGL_NATIVE_PROJECTION_STACK 2u
#define PS4OGL_NATIVE_TEXTURE_STACK 2u
#define PS4OGL_NATIVE_COLOR_STACK 16u

typedef struct _PS4OGL_NATIVE_CLIENT_ARRAY
{
    GLboolean Enabled;
    GLint Size;
    GLenum Type;
    GLsizei StrideB;
    const GLvoid *Pointer;
    struct _PS4OGL_GL3_BUFFER *Buffer;
} PS4OGL_NATIVE_CLIENT_ARRAY, *PPS4OGL_NATIVE_CLIENT_ARRAY;

typedef struct _PS4OGL_NATIVE_STATE
{
    GLenum Error;
    GLenum RenderMode;
    BOOL InsideBeginEnd;
    BOOL InsideDisplayList;
    GLenum BeginMode;
    PS4GPU_VERTEX *ImmediateVertices;
    ULONG ImmediateVertexCount;
    ULONG ImmediateVertexCapacity;
    GLuint ListBase;

    GLenum MatrixMode;
    GLfloat ModelViewMatrix[16];
    GLfloat ProjectionMatrix[16];
    GLfloat TextureMatrix[16];
    GLfloat ColorMatrix[16];
    GLfloat ModelViewStack[PS4OGL_NATIVE_MODELVIEW_STACK][16];
    GLfloat ProjectionStack[PS4OGL_NATIVE_PROJECTION_STACK][16];
    GLfloat TextureStack[PS4OGL_NATIVE_TEXTURE_STACK][16];
    GLfloat ColorStack[PS4OGL_NATIVE_COLOR_STACK][16];
    ULONG ModelViewStackDepth;
    ULONG ProjectionStackDepth;
    ULONG TextureStackDepth;
    ULONG ColorStackDepth;

    struct
    {
        GLint X;
        GLint Y;
        GLsizei Width;
        GLsizei Height;
        GLclampd Near;
        GLclampd Far;
    } Viewport;
    struct
    {
        GLboolean Enabled;
        GLint X;
        GLint Y;
        GLsizei Width;
        GLsizei Height;
    } Scissor;
    struct
    {
        GLfloat ClearColor[4];
        GLubyte ColorMask;
        GLenum DrawBuffer;
        GLenum ReadBuffer;
        GLboolean BlendEnabled;
        GLenum BlendSrc;
        GLenum BlendDst;
        GLenum BlendSrcAlpha;
        GLenum BlendDstAlpha;
        GLboolean AlphaEnabled;
        GLboolean ColorLogicOpEnabled;
        GLboolean IndexLogicOpEnabled;
        GLboolean DitherEnabled;
        GLenum BlendEquationRgb;
        GLenum BlendEquationAlpha;
        GLfloat BlendColor[4];
    } Color;
    struct
    {
        GLboolean Test;
        GLboolean Mask;
        GLenum Func;
        GLclampd Clear;
        GLuint *Buffer;
        ULONG Width;
        ULONG Height;
    } Depth;
    struct
    {
        GLboolean Enabled;
        GLint Clear;
        GLint Ref;
        GLuint ValueMask;
        GLuint WriteMask;
        GLenum Function;
        GLenum FailFunc;
        GLenum ZFailFunc;
        GLenum ZPassFunc;
        GLint BackRef;
        GLuint BackValueMask;
        GLuint BackWriteMask;
        GLenum BackFunction;
        GLenum BackFailFunc;
        GLenum BackZFailFunc;
        GLenum BackZPassFunc;
        GLenum ActiveFace;
    } Stencil;
    struct
    {
        GLboolean CullFlag;
        GLenum CullFaceMode;
        GLenum FrontFace;
        GLenum FrontMode;
        GLenum BackMode;
        GLboolean Unfilled;
        GLboolean OffsetAny;
        GLboolean SmoothFlag;
        GLboolean StippleFlag;
        GLfloat OffsetFactor;
        GLfloat OffsetUnits;
        GLfloat PointSize;
        GLfloat LineWidth;
    } Polygon;
    struct
    {
        GLboolean Enabled;
        GLenum Target;
    } Texture;
    struct
    {
        GLboolean Enabled;
        GLenum ShadeModel;
    } Light;
    struct
    {
        GLboolean Enabled;
    } Fog;
    struct
    {
        GLboolean AnyClip;
    } Transform;
    struct
    {
        PS4OGL_NATIVE_CLIENT_ARRAY Vertex;
        PS4OGL_NATIVE_CLIENT_ARRAY Normal;
        PS4OGL_NATIVE_CLIENT_ARRAY Color;
        PS4OGL_NATIVE_CLIENT_ARRAY TexCoord;
    } Array;
    struct
    {
        GLfloat Normal[3];
        GLfloat TexCoord[4];
        GLubyte ByteColor[4];
        GLfloat Color[4];
    } Current;
    struct
    {
        GLboolean SwapBytes;
        GLint RowLength;
        GLint SkipRows;
        GLint SkipPixels;
        GLint Alignment;
    } Pack;
    struct
    {
        GLboolean SwapBytes;
        GLint RowLength;
        GLint SkipRows;
        GLint SkipPixels;
        GLint Alignment;
    } Unpack;
    GLboolean Caps[32];
} PS4OGL_NATIVE_STATE, *PPS4OGL_NATIVE_STATE;

typedef enum _PS4OGL_NATIVE_MATRIX
{
    Ps4OglNativeModelView = 0,
    Ps4OglNativeProjection,
    Ps4OglNativeTexture,
    Ps4OglNativeColor
} PS4OGL_NATIVE_MATRIX;

VOID Ps4OglNativeInitializeState(
    _Out_ PPS4OGL_NATIVE_STATE State,
    _In_ ULONG Width,
    _In_ ULONG Height);
VOID Ps4OglNativeDestroyState(_Inout_ PPS4OGL_NATIVE_STATE State);
BOOL Ps4OglNativeEnsureDepthBuffer(
    _Inout_ PPS4OGL_NATIVE_STATE State,
    _In_ ULONG Width,
    _In_ ULONG Height);
VOID Ps4OglNativeSetError(
    _In_opt_ PPS4OGL_NATIVE_STATE State,
    _In_ GLenum Error,
    _In_opt_ LPCSTR Where);
GLfloat *Ps4OglNativeCurrentMatrix(
    _Inout_ PPS4OGL_NATIVE_STATE State);
const GLfloat *Ps4OglNativeCurrentMatrixConst(
    _In_ const PS4OGL_NATIVE_STATE *State);
VOID Ps4OglNativeMultiplyMatrix(
    _Inout_ PPS4OGL_NATIVE_STATE State,
    _In_reads_(16) const GLfloat *Operand);

/* Host callback implemented in ps4ogl.c. */
PPS4OGL_NATIVE_STATE Ps4OglGetCurrentNativeState(VOID);

#endif /* PS4OGL_NATIVE_H */
