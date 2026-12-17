/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Mesa-independent OpenGL 1.x state implementation.
 */

#define WIN32_LEAN_AND_MEAN
#define WIN32_NO_STATUS
#include <windows.h>
#include <string.h>

#include "ps4ogl_native.h"
#include "ps4ogl_gl3.h"

static const GLfloat Ps4OglIdentityMatrix[16] =
{
    1.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 1.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 1.0f, 0.0f,
    0.0f, 0.0f, 0.0f, 1.0f
};

VOID
Ps4OglNativeInitializeState(
    _Out_ PPS4OGL_NATIVE_STATE State,
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    if (State == NULL)
        return;

    ZeroMemory(State, sizeof(*State));
    State->Error = GL_NO_ERROR;
    State->RenderMode = GL_RENDER;
    State->MatrixMode = GL_MODELVIEW;
    CopyMemory(State->ModelViewMatrix, Ps4OglIdentityMatrix, sizeof(Ps4OglIdentityMatrix));
    CopyMemory(State->ProjectionMatrix, Ps4OglIdentityMatrix, sizeof(Ps4OglIdentityMatrix));
    CopyMemory(State->TextureMatrix, Ps4OglIdentityMatrix, sizeof(Ps4OglIdentityMatrix));
    CopyMemory(State->ColorMatrix, Ps4OglIdentityMatrix, sizeof(Ps4OglIdentityMatrix));

    State->Viewport.Width = (GLsizei)Width;
    State->Viewport.Height = (GLsizei)Height;
    State->Scissor.Width = (GLsizei)Width;
    State->Scissor.Height = (GLsizei)Height;
    State->Viewport.Near = 0.0;
    State->Viewport.Far = 1.0;
    State->Color.ColorMask = 0x0Fu;
    State->Color.DrawBuffer = GL_BACK;
    State->Color.ReadBuffer = GL_BACK;
    State->Color.BlendSrc = GL_ONE;
    State->Color.BlendDst = GL_ZERO;
    State->Color.BlendSrcAlpha = GL_ONE;
    State->Color.BlendDstAlpha = GL_ZERO;
    State->Color.BlendEquationRgb = GL_FUNC_ADD;
    State->Color.BlendEquationAlpha = GL_FUNC_ADD;
    State->Color.DitherEnabled = GL_TRUE;
    State->Depth.Mask = GL_TRUE;
    State->Depth.Func = GL_LESS;
    State->Depth.Clear = 1.0;
    State->Stencil.WriteMask = ~0u;
    State->Stencil.BackWriteMask = ~0u;
    State->Stencil.ValueMask = ~0u;
    State->Stencil.BackValueMask = ~0u;
    State->Stencil.Function = GL_ALWAYS;
    State->Stencil.BackFunction = GL_ALWAYS;
    State->Stencil.FailFunc = GL_KEEP;
    State->Stencil.ZFailFunc = GL_KEEP;
    State->Stencil.ZPassFunc = GL_KEEP;
    State->Stencil.BackFailFunc = GL_KEEP;
    State->Stencil.BackZFailFunc = GL_KEEP;
    State->Stencil.BackZPassFunc = GL_KEEP;
    State->Stencil.ActiveFace = GL_FRONT_AND_BACK;
    State->Polygon.CullFaceMode = GL_BACK;
    State->Polygon.FrontFace = GL_CCW;
    State->Polygon.FrontMode = GL_FILL;
    State->Polygon.BackMode = GL_FILL;
    State->Polygon.PointSize = 1.0f;
    State->Polygon.LineWidth = 1.0f;
    State->Light.ShadeModel = GL_SMOOTH;
    State->Texture.Target = GL_TEXTURE_2D;
    State->Current.Normal[2] = 1.0f;
    State->Current.ByteColor[0] = 255u;
    State->Current.ByteColor[1] = 255u;
    State->Current.ByteColor[2] = 255u;
    State->Current.ByteColor[3] = 255u;
    State->Current.Color[0] = 1.0f;
    State->Current.Color[1] = 1.0f;
    State->Current.Color[2] = 1.0f;
    State->Current.Color[3] = 1.0f;
    State->Current.TexCoord[3] = 1.0f;
    State->Pack.Alignment = 4;
    State->Unpack.Alignment = 4;
}

VOID
Ps4OglNativeDestroyState(
    _Inout_ PPS4OGL_NATIVE_STATE State)
{
    if (State == NULL)
        return;
    Ps4OglGl3ReleaseTextureBuffer(State->Array.Vertex.Buffer);
    Ps4OglGl3ReleaseTextureBuffer(State->Array.Normal.Buffer);
    Ps4OglGl3ReleaseTextureBuffer(State->Array.Color.Buffer);
    Ps4OglGl3ReleaseTextureBuffer(State->Array.TexCoord.Buffer);
    if (State->ImmediateVertices != NULL)
    {
        HeapFree(GetProcessHeap(), 0, State->ImmediateVertices);
        State->ImmediateVertices = NULL;
    }
    if (State->Depth.Buffer != NULL)
    {
        HeapFree(GetProcessHeap(), 0, State->Depth.Buffer);
        State->Depth.Buffer = NULL;
    }
    State->ImmediateVertexCapacity = 0;
    State->ImmediateVertexCount = 0;
    State->Depth.Width = 0;
    State->Depth.Height = 0;
}

BOOL
Ps4OglNativeEnsureDepthBuffer(
    _Inout_ PPS4OGL_NATIVE_STATE State,
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    SIZE_T Count;
    GLuint *Buffer;

    if (State == NULL || Width == 0 || Height == 0)
        return FALSE;
    if (State->Depth.Buffer != NULL &&
        State->Depth.Width == Width &&
        State->Depth.Height == Height)
    {
        return TRUE;
    }
    Count = (SIZE_T)Width * (SIZE_T)Height;
    if (Count > SIZE_MAX / sizeof(GLuint))
        return FALSE;
    if (State->Depth.Buffer == NULL)
        Buffer = (GLuint *)HeapAlloc(GetProcessHeap(), 0, Count * sizeof(GLuint));
    else
        Buffer = (GLuint *)HeapReAlloc(GetProcessHeap(), 0, State->Depth.Buffer,
                                       Count * sizeof(GLuint));
    if (Buffer == NULL)
        return FALSE;
    State->Depth.Buffer = Buffer;
    State->Depth.Width = Width;
    State->Depth.Height = Height;
    for (SIZE_T I = 0; I < Count; I++)
        Buffer[I] = 0xFFFFFFFFu;
    return TRUE;
}

VOID
Ps4OglNativeSetError(
    _In_opt_ PPS4OGL_NATIVE_STATE State,
    _In_ GLenum Error,
    _In_opt_ LPCSTR Where)
{
    UNREFERENCED_PARAMETER(Where);
    if (State != NULL && State->Error == GL_NO_ERROR)
        State->Error = Error;
}

GLfloat *
Ps4OglNativeCurrentMatrix(
    _Inout_ PPS4OGL_NATIVE_STATE State)
{
    if (State == NULL)
        return NULL;
    switch (State->MatrixMode)
    {
        case GL_PROJECTION:
            return State->ProjectionMatrix;
        case GL_TEXTURE:
            return State->TextureMatrix;
        case GL_COLOR:
            return State->ColorMatrix;
        default:
            return State->ModelViewMatrix;
    }
}

const GLfloat *
Ps4OglNativeCurrentMatrixConst(
    _In_ const PS4OGL_NATIVE_STATE *State)
{
    if (State == NULL)
        return NULL;
    switch (State->MatrixMode)
    {
        case GL_PROJECTION:
            return State->ProjectionMatrix;
        case GL_TEXTURE:
            return State->TextureMatrix;
        case GL_COLOR:
            return State->ColorMatrix;
        default:
            return State->ModelViewMatrix;
    }
}

VOID
Ps4OglNativeMultiplyMatrix(
    _Inout_ PPS4OGL_NATIVE_STATE State,
    _In_reads_(16) const GLfloat *Operand)
{
    GLfloat Product[16];
    const GLfloat *Current;
    ULONG Col, Row;

    Current = Ps4OglNativeCurrentMatrix(State);
    if (Current == NULL || Operand == NULL)
        return;
    for (Col = 0; Col < 4u; Col++)
    {
        for (Row = 0; Row < 4u; Row++)
        {
            Product[Col * 4u + Row] =
                Current[Row] * Operand[Col * 4u] +
                Current[4u + Row] * Operand[Col * 4u + 1u] +
                Current[8u + Row] * Operand[Col * 4u + 2u] +
                Current[12u + Row] * Operand[Col * 4u + 3u];
        }
    }
    CopyMemory(Ps4OglNativeCurrentMatrix(State), Product, sizeof(Product));
}
