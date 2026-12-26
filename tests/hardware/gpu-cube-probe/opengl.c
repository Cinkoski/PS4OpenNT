/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"

#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>

#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB  0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001

typedef HGLRC (WINAPI *PFN_WGL_CREATE_CONTEXT_ATTRIBS)(HDC, HGLRC, const int *);
typedef BOOL (WINAPI *PFN_WGL_SWAP_INTERVAL)(int);

typedef struct
{
    HWND Window;
    HDC Dc;
    HGLRC Context;
} CUBE_GL_WINDOW;

typedef struct
{
    PFNGLGENVERTEXARRAYSPROC GenVertexArrays;
    PFNGLBINDVERTEXARRAYPROC BindVertexArray;
    PFNGLDELETEVERTEXARRAYSPROC DeleteVertexArrays;
    PFNGLGENBUFFERSPROC GenBuffers;
    PFNGLBINDBUFFERPROC BindBuffer;
    PFNGLBUFFERDATAPROC BufferData;
    PFNGLDELETEBUFFERSPROC DeleteBuffers;
    PFNGLCREATESHADERPROC CreateShader;
    PFNGLSHADERSOURCEPROC ShaderSource;
    PFNGLCOMPILESHADERPROC CompileShader;
    PFNGLGETSHADERIVPROC GetShaderiv;
    PFNGLGETSHADERINFOLOGPROC GetShaderInfoLog;
    PFNGLDELETESHADERPROC DeleteShader;
    PFNGLCREATEPROGRAMPROC CreateProgram;
    PFNGLATTACHSHADERPROC AttachShader;
    PFNGLLINKPROGRAMPROC LinkProgram;
    PFNGLGETPROGRAMIVPROC GetProgramiv;
    PFNGLGETPROGRAMINFOLOGPROC GetProgramInfoLog;
    PFNGLUSEPROGRAMPROC UseProgram;
    PFNGLDELETEPROGRAMPROC DeleteProgram;
    PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer;
    PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray;
} CUBE_GL3_FUNCTIONS;

static const char CubeGL3VertexShader[] =
    "#version 330 core\n"
    "layout(location = 0) in vec4 Position;\n"
    "layout(location = 1) in vec4 Color;\n"
    "out vec4 VertexColor;\n"
    "void main() { gl_Position = Position; VertexColor = Color; }\n";

static const char CubeGL3FragmentShader[] =
    "#version 330 core\n"
    "in vec4 VertexColor;\n"
    "out vec4 FragmentColor;\n"
    "void main() { FragmentColor = VertexColor; }\n";

static BOOL CubeGLOpen(
    CUBE_GL_WINDOW *Gl,
    HWND Window,
    CUBE_RESULT *Result)
{
    PIXELFORMATDESCRIPTOR Format = {0};
    int Index;

    ZeroMemory(Gl, sizeof(*Gl));
    Gl->Window = Window;
    Format.nSize = sizeof(Format);
    Format.nVersion = 1;
    Format.dwFlags = PFD_DRAW_TO_WINDOW |
                     PFD_SUPPORT_OPENGL |
                     PFD_DOUBLEBUFFER;
    Format.iPixelType = PFD_TYPE_RGBA;
    Format.cColorBits = 32;
    Format.cDepthBits = 0;
    Format.iLayerType = PFD_MAIN_PLANE;
    Gl->Dc = GetDC(Window);
    if (Gl->Dc == NULL)
        return CubeFail(Result, "get-dc", E_FAIL);
    Index = ChoosePixelFormat(Gl->Dc, &Format);
    if (Index == 0)
        return CubeFail(
            Result, "choose-pixel-format",
            HRESULT_FROM_WIN32(GetLastError()));
    if (!SetPixelFormat(Gl->Dc, Index, &Format))
        return CubeFail(
            Result, "set-pixel-format",
            HRESULT_FROM_WIN32(GetLastError()));
    Gl->Context = wglCreateContext(Gl->Dc);
    if (Gl->Context == NULL)
        return CubeFail(
            Result, "create-context",
            HRESULT_FROM_WIN32(GetLastError()));
    if (!wglMakeCurrent(Gl->Dc, Gl->Context))
        return CubeFail(
            Result, "make-current",
            HRESULT_FROM_WIN32(GetLastError()));
    return TRUE;
}

static VOID CubeGLClose(CUBE_GL_WINDOW *Gl)
{
    wglMakeCurrent(NULL, NULL);
    if (Gl->Context != NULL)
        wglDeleteContext(Gl->Context);
    if (Gl->Dc != NULL)
        ReleaseDC(Gl->Window, Gl->Dc);
    ZeroMemory(Gl, sizeof(*Gl));
}

static BOOL CubeGLCheck(CUBE_RESULT *Result, const char *Stage)
{
    GLenum Error = glGetError();

    if (Error == GL_NO_ERROR)
        return TRUE;
    return CubeFail(
        Result, Stage,
        MAKE_HRESULT(SEVERITY_ERROR, FACILITY_ITF, Error));
}

static VOID CubeGLSamplePixels(CUBE_RESULT *Result)
{
    GLubyte Pixel[4];
    UINT X, Y;

    Result->TotalSamples = 25;
    for (Y = 0; Y < 5; ++Y)
    {
        for (X = 0; X < 5; ++X)
        {
            glReadPixels(
                (GLint)((CUBE_WIDTH - 1) * (X + 1) / 6),
                (GLint)((CUBE_HEIGHT - 1) * (Y + 1) / 6),
                1,
                1,
                GL_RGBA,
                GL_UNSIGNED_BYTE,
                Pixel);
            Result->NonBlackSamples +=
                Pixel[0] != 0 || Pixel[1] != 0 || Pixel[2] != 0;
        }
    }
}

static VOID CubeGLPrintInfo(CUBE_RESULT *Result)
{
    const GLubyte *Version = glGetString(GL_VERSION);
    const GLubyte *Renderer = glGetString(GL_RENDERER);
    unsigned int Major = 0, Minor = 0;

    if (Version != NULL)
        (void)sscanf((const char *)Version, "%u.%u", &Major, &Minor);
    if (Major != 0)
        Result->FeatureLevel = (Major << 8) | Minor;
    printf(
        "CUBE_INFO api=%s version=\"%s\" renderer=\"%s\"\n",
        Result->Api,
        Version != NULL ? (const char *)Version : "<null>",
        Renderer != NULL ? (const char *)Renderer : "<null>");
    fflush(stdout);
}

static BOOL CubeGLPresent(
    CUBE_GL_WINDOW *Gl,
    CUBE_RESULT *Result)
{
    if (!CubeGLCheck(Result, "draw"))
        return FALSE;
    if (!SwapBuffers(Gl->Dc))
        return CubeFail(
            Result, "present",
            HRESULT_FROM_WIN32(GetLastError()));
    ++Result->Frames;
    return TRUE;
}

BOOL CubeOpenGL1(HWND Window, CUBE_RESULT *Result)
{
    CUBE_GL_WINDOW Gl;
    CUBE_CLIP_VERTEX Vertices[CUBE_VERTEX_COUNT];
    DWORD Start, Elapsed;
    BOOL Sampled = FALSE, ScreenSampled = FALSE, Passed = FALSE;
    UINT I;
    PFN_WGL_SWAP_INTERVAL SwapInterval;

    if (!CubeGLOpen(&Gl, Window, Result))
        goto cleanup;
    CubeGLPrintInfo(Result);
    SwapInterval =
        (PFN_WGL_SWAP_INTERVAL)wglGetProcAddress("wglSwapIntervalEXT");
    if (SwapInterval != NULL)
        SwapInterval(0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    if (!CubeGLCheck(Result, "setup"))
        goto cleanup;

    Start = GetTickCount();
    while (CubeLoopShouldContinue(Result, Start, &Elapsed))
    {
        CubeBuildClipVertices(Vertices, Elapsed);
        glClear(GL_COLOR_BUFFER_BIT);
        glBegin(GL_TRIANGLES);
        for (I = 0; I < CUBE_VERTEX_COUNT; ++I)
        {
            glColor4fv(Vertices[I].Color);
            glVertex4fv(Vertices[I].Position);
        }
        glEnd();
        if (!Sampled)
        {
            CubeGLSamplePixels(Result);
            if (Result->NonBlackSamples == 0)
            {
                CubeFail(Result, "readback-empty", E_FAIL);
                goto cleanup;
            }
            Sampled = TRUE;
        }
        if (!CubeGLPresent(&Gl, Result))
            goto cleanup;
        if (!ScreenSampled && Elapsed >= 1000)
        {
            if (!CubeVerifyScreen(Window, Result))
                goto cleanup;
            ScreenSampled = TRUE;
        }
    }
    Passed = Result->Stage == NULL;

cleanup:
    CubeGLClose(&Gl);
    return Passed;
}

static PROC CubeGL3Load(const char *Name, BOOL *Loaded)
{
    PROC Function = wglGetProcAddress(Name);

    if (Function == NULL)
        *Loaded = FALSE;
    return Function;
}

static BOOL CubeGL3LoadFunctions(CUBE_GL3_FUNCTIONS *Functions)
{
    BOOL Loaded = TRUE;

    Functions->GenVertexArrays =
        (PFNGLGENVERTEXARRAYSPROC)
        CubeGL3Load("glGenVertexArrays", &Loaded);
    Functions->BindVertexArray =
        (PFNGLBINDVERTEXARRAYPROC)
        CubeGL3Load("glBindVertexArray", &Loaded);
    Functions->DeleteVertexArrays =
        (PFNGLDELETEVERTEXARRAYSPROC)
        CubeGL3Load("glDeleteVertexArrays", &Loaded);
    Functions->GenBuffers =
        (PFNGLGENBUFFERSPROC)
        CubeGL3Load("glGenBuffers", &Loaded);
    Functions->BindBuffer =
        (PFNGLBINDBUFFERPROC)
        CubeGL3Load("glBindBuffer", &Loaded);
    Functions->BufferData =
        (PFNGLBUFFERDATAPROC)
        CubeGL3Load("glBufferData", &Loaded);
    Functions->DeleteBuffers =
        (PFNGLDELETEBUFFERSPROC)
        CubeGL3Load("glDeleteBuffers", &Loaded);
    Functions->CreateShader =
        (PFNGLCREATESHADERPROC)
        CubeGL3Load("glCreateShader", &Loaded);
    Functions->ShaderSource =
        (PFNGLSHADERSOURCEPROC)
        CubeGL3Load("glShaderSource", &Loaded);
    Functions->CompileShader =
        (PFNGLCOMPILESHADERPROC)
        CubeGL3Load("glCompileShader", &Loaded);
    Functions->GetShaderiv =
        (PFNGLGETSHADERIVPROC)
        CubeGL3Load("glGetShaderiv", &Loaded);
    Functions->GetShaderInfoLog =
        (PFNGLGETSHADERINFOLOGPROC)
        CubeGL3Load("glGetShaderInfoLog", &Loaded);
    Functions->DeleteShader =
        (PFNGLDELETESHADERPROC)
        CubeGL3Load("glDeleteShader", &Loaded);
    Functions->CreateProgram =
        (PFNGLCREATEPROGRAMPROC)
        CubeGL3Load("glCreateProgram", &Loaded);
    Functions->AttachShader =
        (PFNGLATTACHSHADERPROC)
        CubeGL3Load("glAttachShader", &Loaded);
    Functions->LinkProgram =
        (PFNGLLINKPROGRAMPROC)
        CubeGL3Load("glLinkProgram", &Loaded);
    Functions->GetProgramiv =
        (PFNGLGETPROGRAMIVPROC)
        CubeGL3Load("glGetProgramiv", &Loaded);
    Functions->GetProgramInfoLog =
        (PFNGLGETPROGRAMINFOLOGPROC)
        CubeGL3Load("glGetProgramInfoLog", &Loaded);
    Functions->UseProgram =
        (PFNGLUSEPROGRAMPROC)
        CubeGL3Load("glUseProgram", &Loaded);
    Functions->DeleteProgram =
        (PFNGLDELETEPROGRAMPROC)
        CubeGL3Load("glDeleteProgram", &Loaded);
    Functions->VertexAttribPointer =
        (PFNGLVERTEXATTRIBPOINTERPROC)
        CubeGL3Load("glVertexAttribPointer", &Loaded);
    Functions->EnableVertexAttribArray =
        (PFNGLENABLEVERTEXATTRIBARRAYPROC)
        CubeGL3Load("glEnableVertexAttribArray", &Loaded);
    return Loaded;
}

static GLuint CubeGL3Compile(
    const CUBE_GL3_FUNCTIONS *Functions,
    GLenum Type,
    const char *Source,
    CUBE_RESULT *Result)
{
    GLuint Shader = Functions->CreateShader(Type);
    GLint Compiled = GL_FALSE;

    if (Shader == 0)
    {
        CubeFail(Result, "create-shader", E_FAIL);
        return 0;
    }
    Functions->ShaderSource(Shader, 1, &Source, NULL);
    Functions->CompileShader(Shader);
    Functions->GetShaderiv(Shader, GL_COMPILE_STATUS, &Compiled);
    if (Compiled != GL_TRUE)
    {
        char Log[1024] = {0};

        Functions->GetShaderInfoLog(
            Shader, sizeof(Log) - 1, NULL, Log);
        printf(
            "CUBE_SHADER_LOG api=gl3 error=\"%s\"\n", Log);
        Functions->DeleteShader(Shader);
        CubeFail(Result, "compile-shader", E_FAIL);
        return 0;
    }
    return Shader;
}

BOOL CubeOpenGL3(HWND Window, CUBE_RESULT *Result)
{
    static const int Attributes[] =
    {
        WGL_CONTEXT_MAJOR_VERSION_ARB, 3,
        WGL_CONTEXT_MINOR_VERSION_ARB, 3,
        WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
        0
    };
    CUBE_GL_WINDOW Gl = {0};
    CUBE_GL3_FUNCTIONS Functions;
    CUBE_CLIP_VERTEX Vertices[CUBE_VERTEX_COUNT];
    PFN_WGL_CREATE_CONTEXT_ATTRIBS CreateContext;
    PFN_WGL_SWAP_INTERVAL SwapInterval;
    HGLRC CoreContext = NULL;
    GLuint Program = 0, VertexShader = 0, PixelShader = 0;
    GLuint Array = 0, Buffer = 0;
    GLint Linked = GL_FALSE;
    DWORD Start, Elapsed;
    BOOL Sampled = FALSE, ScreenSampled = FALSE;
    BOOL Passed = FALSE, Loaded = FALSE;

    if (!CubeGLOpen(&Gl, Window, Result))
        goto cleanup;
    CreateContext =
        (PFN_WGL_CREATE_CONTEXT_ATTRIBS)
        wglGetProcAddress("wglCreateContextAttribsARB");
    if (CreateContext == NULL)
    {
        CubeFail(Result, "query-core-context", E_NOTIMPL);
        goto cleanup;
    }
    CoreContext = CreateContext(Gl.Dc, NULL, Attributes);
    if (CoreContext == NULL)
    {
        CubeFail(
            Result, "create-core-context",
            HRESULT_FROM_WIN32(GetLastError()));
        goto cleanup;
    }
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(Gl.Context);
    Gl.Context = CoreContext;
    if (!wglMakeCurrent(Gl.Dc, Gl.Context))
    {
        CubeFail(
            Result, "make-core-current",
            HRESULT_FROM_WIN32(GetLastError()));
        goto cleanup;
    }
    Result->FeatureLevel = 0x0303;
    CubeGLPrintInfo(Result);

    ZeroMemory(&Functions, sizeof(Functions));
    if (!CubeGL3LoadFunctions(&Functions))
    {
        CubeFail(Result, "load-gl3-functions", E_NOTIMPL);
        goto cleanup;
    }
    Loaded = TRUE;
    VertexShader = CubeGL3Compile(
        &Functions, GL_VERTEX_SHADER, CubeGL3VertexShader, Result);
    if (VertexShader == 0)
        goto cleanup;
    PixelShader = CubeGL3Compile(
        &Functions, GL_FRAGMENT_SHADER, CubeGL3FragmentShader, Result);
    if (PixelShader == 0)
        goto cleanup;
    Program = Functions.CreateProgram();
    if (Program == 0)
    {
        CubeFail(Result, "create-program", E_FAIL);
        goto cleanup;
    }
    Functions.AttachShader(Program, VertexShader);
    Functions.AttachShader(Program, PixelShader);
    Functions.LinkProgram(Program);
    Functions.GetProgramiv(Program, GL_LINK_STATUS, &Linked);
    if (Linked != GL_TRUE)
    {
        char Log[1024] = {0};

        Functions.GetProgramInfoLog(
            Program, sizeof(Log) - 1, NULL, Log);
        printf(
            "CUBE_PROGRAM_LOG api=gl3 error=\"%s\"\n", Log);
        CubeFail(Result, "link-program", E_FAIL);
        goto cleanup;
    }
    Functions.GenVertexArrays(1, &Array);
    Functions.BindVertexArray(Array);
    Functions.GenBuffers(1, &Buffer);
    Functions.BindBuffer(GL_ARRAY_BUFFER, Buffer);
    Functions.BufferData(
        GL_ARRAY_BUFFER,
        sizeof(Vertices),
        NULL,
        GL_STREAM_DRAW);
    Functions.VertexAttribPointer(
        0, 4, GL_FLOAT, GL_FALSE, sizeof(Vertices[0]), NULL);
    Functions.EnableVertexAttribArray(0);
    Functions.VertexAttribPointer(
        1,
        4,
        GL_FLOAT,
        GL_FALSE,
        sizeof(Vertices[0]),
        (const void *)(ULONG_PTR)FIELD_OFFSET(CUBE_CLIP_VERTEX, Color));
    Functions.EnableVertexAttribArray(1);
    Functions.UseProgram(Program);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glViewport(0, 0, CUBE_WIDTH, CUBE_HEIGHT);
    SwapInterval =
        (PFN_WGL_SWAP_INTERVAL)wglGetProcAddress("wglSwapIntervalEXT");
    if (SwapInterval != NULL)
        SwapInterval(0);
    if (!CubeGLCheck(Result, "setup"))
        goto cleanup;

    Start = GetTickCount();
    while (CubeLoopShouldContinue(Result, Start, &Elapsed))
    {
        CubeBuildClipVertices(Vertices, Elapsed);
        Functions.BufferData(
            GL_ARRAY_BUFFER,
            sizeof(Vertices),
            Vertices,
            GL_STREAM_DRAW);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, CUBE_VERTEX_COUNT);
        if (!Sampled)
        {
            CubeGLSamplePixels(Result);
            if (Result->NonBlackSamples == 0)
            {
                CubeFail(Result, "readback-empty", E_FAIL);
                goto cleanup;
            }
            Sampled = TRUE;
        }
        if (!CubeGLPresent(&Gl, Result))
            goto cleanup;
        if (!ScreenSampled && Elapsed >= 1000)
        {
            if (!CubeVerifyScreen(Window, Result))
                goto cleanup;
            ScreenSampled = TRUE;
        }
    }
    Passed = Result->Stage == NULL;

cleanup:
    if (Loaded)
    {
        if (Buffer != 0)
            Functions.DeleteBuffers(1, &Buffer);
        if (Array != 0)
            Functions.DeleteVertexArrays(1, &Array);
        if (Program != 0)
            Functions.DeleteProgram(Program);
        if (PixelShader != 0)
            Functions.DeleteShader(PixelShader);
        if (VertexShader != 0)
            Functions.DeleteShader(VertexShader);
    }
    CubeGLClose(&Gl);
    return Passed;
}
