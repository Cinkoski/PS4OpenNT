/*
 * PROJECT:     PS4OpenNT OpenGL hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Float framebuffers and blits, program limits and shared contexts
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#include <windows.h>
#include <math.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>

#ifdef _WIN64
#define ARCH "x64"
#else
#define ARCH "x86"
#endif

#define SIZE 32
/* A case that takes longer has hung; ps4d3d11test uses the same limit. */
#define CASE_LIMIT_MS 60000

/* Declared here so that the test does not depend on the GL headers of the SDK. */
typedef unsigned int GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef float GLfloat;
typedef char GLchar;

#define GL_NO_ERROR                 0
#define GL_BACK                     0x0405
#define GL_R11F_G11F_B10F           0x8C3A
#define GL_RGB16F                   0x881B
#define GL_R32F                     0x822E
#define GL_RG16F                    0x822F
#define GL_ARRAY_BUFFER             0x8892
#define GL_STATIC_DRAW              0x88E4
#define GL_UNIFORM_BUFFER           0x8A11
#define GL_TRIANGLES                0x0004
#define GL_TEXTURE0                 0x84C0
#define GL_ONE                      1
#define GL_BLEND                    0x0BE2
#define GL_SCISSOR_TEST             0x0C11
#define GL_TEXTURE_2D               0x0DE1
#define GL_UNSIGNED_BYTE            0x1401
#define GL_FLOAT                    0x1406
#define GL_RGBA                     0x1908
#define GL_VENDOR                   0x1F00
#define GL_RENDERER                 0x1F01
#define GL_VERSION                  0x1F02
#define GL_NEAREST                  0x2600
#define GL_LINEAR                   0x2601
#define GL_TEXTURE_MAG_FILTER       0x2800
#define GL_TEXTURE_MIN_FILTER       0x2801
#define GL_COLOR_BUFFER_BIT         0x4000
#define GL_RGBA8                    0x8058
#define GL_RGBA32F                  0x8814
#define GL_RGBA16F                  0x881A
#define GL_MAX_TEXTURE_IMAGE_UNITS  0x8872
#define GL_FRAGMENT_SHADER          0x8B30
#define GL_VERTEX_SHADER            0x8B31
#define GL_COMPILE_STATUS           0x8B81
#define GL_LINK_STATUS              0x8B82
#define GL_MAX_FRAGMENT_UNIFORM_BLOCKS 0x8A2D
#define GL_READ_FRAMEBUFFER         0x8CA8
#define GL_DRAW_FRAMEBUFFER         0x8CA9
#define GL_FRAMEBUFFER_COMPLETE     0x8CD5
#define GL_COLOR_ATTACHMENT0        0x8CE0
#define GL_FRAMEBUFFER              0x8D40

#define GL11_FUNCTIONS(X) \
    X(void, BindTexture, (GLenum, GLuint)) \
    X(void, BlendFunc, (GLenum, GLenum)) \
    X(void, Clear, (GLbitfield)) \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
    X(void, DeleteTextures, (GLsizei, const GLuint *)) \
    X(void, Disable, (GLenum)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei)) \
    X(void, CopyTexSubImage2D, (GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei)) \
    X(void, DrawBuffer, (GLenum)) \
    X(void, Enable, (GLenum)) \
    X(void, Finish, (void)) \
    X(void, GetTexImage, (GLenum, GLint, GLenum, GLenum, void *)) \
    X(void, ReadBuffer, (GLenum)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, GenTextures, (GLsizei, GLuint *)) \
    X(GLenum, GetError, (void)) \
    X(void, GetIntegerv, (GLenum, GLint *)) \
    X(const unsigned char *, GetString, (GLenum)) \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
    X(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei))

#define GL_EXTENSION_FUNCTIONS(X) \
    X(void, ActiveTexture, (GLenum)) \
    X(void, AttachShader, (GLuint, GLuint)) \
    X(void, BindBuffer, (GLenum, GLuint)) \
    X(void, BindBufferBase, (GLenum, GLuint, GLuint)) \
    X(void, BufferData, (GLenum, ptrdiff_t, const void *, GLenum)) \
    X(void, EnableVertexAttribArray, (GLuint)) \
    X(void, GenBuffers, (GLsizei, GLuint *)) \
    X(GLuint, GetUniformBlockIndex, (GLuint, const GLchar *)) \
    X(GLint, GetUniformLocation, (GLuint, const GLchar *)) \
    X(void, Uniform1i, (GLint, GLint)) \
    X(void, UniformBlockBinding, (GLuint, GLuint, GLuint)) \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, unsigned char, GLsizei, const void *)) \
    X(void, BindFramebuffer, (GLenum, GLuint)) \
    X(void, BindVertexArray, (GLuint)) \
    X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    X(GLenum, CheckFramebufferStatus, (GLenum)) \
    X(void, CompileShader, (GLuint)) \
    X(GLuint, CreateProgram, (void)) \
    X(GLuint, CreateShader, (GLenum)) \
    X(void, DeleteFramebuffers, (GLsizei, const GLuint *)) \
    X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(void, GenFramebuffers, (GLsizei, GLuint *)) \
    X(void, GenVertexArrays, (GLsizei, GLuint *)) \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    X(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    X(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, LinkProgram, (GLuint)) \
    X(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
    X(void, UseProgram, (GLuint))

#define DECLARE(Return, Name, Arguments) static Return (APIENTRY *gl##Name) Arguments;
GL11_FUNCTIONS(DECLARE)
GL_EXTENSION_FUNCTIONS(DECLARE)

typedef struct { GLuint Framebuffer, Texture; int Width, Height; } TARGET;

static BOOL (WINAPI *wglMake)(HDC, HGLRC);
static BOOL (WINAPI *wglDelete)(HGLRC);
static HGLRC (WINAPI *wglCreateShared)(HDC, HGLRC, const int *);

static HANDLE Log = INVALID_HANDLE_VALUE;
static UINT Failed, Total;
static const char *volatile Current;
static volatile DWORD CurrentStart;

static void Print(const char *Format, ...)
{
    char Line[1024];
    va_list Args;
    DWORD Written;
    int Length;

    va_start(Args, Format);
    Length = _vsnprintf(Line, sizeof(Line) - 2, Format, Args);
    va_end(Args);
    if (Length < 0 || Length > (int)sizeof(Line) - 2)
        Length = sizeof(Line) - 2;
    Line[Length++] = '\r';
    Line[Length++] = '\n';
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Line, Length, &Written, NULL);
    if (Log != INVALID_HANDLE_VALUE)
        WriteFile(Log, Line, Length, &Written, NULL);
}

/* gpu-session.py reads "RUN name" and "PASS name"; a name has no spaces. */
static void Run(const char *Name)
{
    Print("RUN  %s", Name);
    CurrentStart = GetTickCount();
    Current = Name;
}

/* Ends the process with the exit code of a hang, because a blocked GL call does not return. */
static DWORD WINAPI Watchdog(void *Argument)
{
    (void)Argument;
    for (;;)
    {
        const char *Name = Current;

        if (Name != NULL && GetTickCount() - CurrentStart > CASE_LIMIT_MS)
        {
            Print("FAIL %s: hang, no progress", Name);
            ExitProcess(3);
        }
        Sleep(1000);
    }
}

static void Result(const char *Name, BOOL Passed)
{
    const GLenum Error = glGetError();

    ++Total;
    if (Error != GL_NO_ERROR)
        Print("FAIL %s: glGetError 0x%04x", Name, Error);
    else
        Print("%s %s", Passed ? "PASS" : "FAIL", Name);
    if (Error != GL_NO_ERROR || !Passed)
        ++Failed;
}

static BOOL CreateTarget(TARGET *T, GLenum Format, int Width, int Height)
{
    T->Width = Width;
    T->Height = Height;
    glGenTextures(1, &T->Texture);
    glBindTexture(GL_TEXTURE_2D, T->Texture);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)Format, Width, Height, 0, GL_RGBA,
                 Format == GL_RGBA8 ? GL_UNSIGNED_BYTE : GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &T->Framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, T->Framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, T->Texture, 0);
    glViewport(0, 0, Width, Height);
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

static void Bind(const TARGET *T)
{
    glBindFramebuffer(GL_FRAMEBUFFER, T->Framebuffer);
    glViewport(0, 0, T->Width, T->Height);
}

static void Clear(const TARGET *T, const float C[4])
{
    Bind(T);
    glClearColor(C[0], C[1], C[2], C[3]);
    glClear(GL_COLOR_BUFFER_BIT);
}

static void Blit(const TARGET *From, const TARGET *To, BOOL Flip, GLenum Filter)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, From->Framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, To->Framebuffer);
    glBlitFramebuffer(0, 0, From->Width, From->Height, 0, Flip ? To->Height : 0,
                      To->Width, Flip ? 0 : To->Height, GL_COLOR_BUFFER_BIT, Filter);
}

/* Checks the rows from Top up to Bottom; row 0 is the first one glReadPixels returns. */
static BOOL CheckRows(const TARGET *T, int Top, int Bottom, const float C[4])
{
    static float Pixels[SIZE * SIZE * 4];
    int i, j;

    Bind(T);
    glReadPixels(0, 0, T->Width, T->Height, GL_RGBA, GL_FLOAT, Pixels);
    for (j = Top; j < Bottom; ++j)
    {
        for (i = 0; i < T->Width * 4; ++i)
        {
            const float Value = Pixels[j * T->Width * 4 + i];

            /* The tolerance covers the rounding of an 8-bit target. */
            if (!(fabsf(Value - C[i % 4]) <= 0.005f))
            {
                Print("     pixel %d,%d channel %d is %d/1000, expected %d/1000", i / 4, j, i % 4,
                      (int)(Value * 1000.0f), (int)(C[i % 4] * 1000.0f));
                return FALSE;
            }
        }
    }
    return TRUE;
}

static BOOL Check(const TARGET *T, const float C[4])
{
    return CheckRows(T, 0, T->Height, C);
}

static GLuint Compile(GLenum Type, const char *Source)
{
    const GLuint Shader = glCreateShader(Type);
    char InfoLog[512] = "";
    GLint Status = 0;

    glShaderSource(Shader, 1, &Source, NULL);
    glCompileShader(Shader);
    glGetShaderiv(Shader, GL_COMPILE_STATUS, &Status);
    if (!Status)
    {
        glGetShaderInfoLog(Shader, sizeof(InfoLog), NULL, InfoLog);
        Print("     compile: %s", InfoLog);
    }
    return Shader;
}

static GLuint LinkPair(const char *Vertex, const char *Fragment)
{
    const GLuint Program = glCreateProgram();
    char InfoLog[512] = "";
    GLint Status = 0;

    glAttachShader(Program, Compile(GL_VERTEX_SHADER, Vertex));
    glAttachShader(Program, Compile(GL_FRAGMENT_SHADER, Fragment));
    glLinkProgram(Program);
    glGetProgramiv(Program, GL_LINK_STATUS, &Status);
    if (!Status)
    {
        glGetProgramInfoLog(Program, sizeof(InfoLog), NULL, InfoLog);
        Print("     link: %s", InfoLog);
        return 0;
    }
    return Program;
}

static GLuint Link(const char *Fragment)
{
    return LinkPair("#version 330 core\n"
                    "void main() {\n"
                    "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
                    "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
                    "}\n", Fragment);
}

static BOOL Draw(const TARGET *T, GLuint Program)
{
    if (Program == 0)
        return FALSE;
    Bind(T);
    glUseProgram(Program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return TRUE;
}

/* Each float format keeps values outside [0, 1] in the channels it stores. */
static void RunFormatCases(void)
{
    static const struct { const char *Name; GLenum Format; float Value[4], Expected[4]; } Formats[] =
    {
        {"format-r32f", GL_R32F, {5.0f, 9.0f, 9.0f, 0.0f}, {5.0f, 0.0f, 0.0f, 1.0f}},
        {"format-rg16f", GL_RG16F, {5.0f, -3.0f, 9.0f, 0.0f}, {5.0f, -3.0f, 0.0f, 1.0f}},
        {"format-rgb16f", GL_RGB16F, {5.0f, -3.0f, 2.0f, 0.0f}, {5.0f, -3.0f, 2.0f, 1.0f}},
        {"format-r11f-g11f-b10f", GL_R11F_G11F_B10F, {4.0f, 2.0f, 8.0f, 0.0f}, {4.0f, 2.0f, 8.0f, 1.0f}},
    };
    TARGET T;
    UINT i;

    for (i = 0; i < ARRAYSIZE(Formats); ++i)
    {
        BOOL Ok;

        Run(Formats[i].Name);
        Ok = CreateTarget(&T, Formats[i].Format, SIZE, SIZE);
        Clear(&T, Formats[i].Value);
        Result(Formats[i].Name, Ok && Check(&T, Formats[i].Expected));
    }
}

static void RunCopyCases(const TARGET *A, const TARGET *B, const TARGET *Bytes)
{
    static const float High[4] = {4.0f, -2.0f, 0.5f, 1.5f};
    static const float Other[4] = {0.25f, 8.0f, -1.0f, 1.0f};
    static const float Zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    static const float Clamped[4] = {1.0f, 0.0f, 0.5f, 1.0f};
    static float Pixels[SIZE * SIZE * 4];
    BOOL Ok = TRUE;
    int i;

    Run("float-upload-and-get");
    for (i = 0; i < SIZE * SIZE * 4; ++i)
        Pixels[i] = High[i % 4];
    glBindTexture(GL_TEXTURE_2D, A->Texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIZE, SIZE, GL_RGBA, GL_FLOAT, Pixels);
    Ok = Check(A, High);
    ZeroMemory(Pixels, sizeof(Pixels));
    glBindTexture(GL_TEXTURE_2D, A->Texture);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, Pixels);
    for (i = 0; i < SIZE * SIZE * 4; ++i)
        Ok = Ok && Pixels[i] == High[i % 4];
    Result("float-upload-and-get", Ok);

    Run("float-copytex-to-rgba8");
    Clear(A, High);
    Clear(Bytes, Zero);
    Bind(A);
    glBindTexture(GL_TEXTURE_2D, Bytes->Texture);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, SIZE, SIZE);
    Result("float-copytex-to-rgba8", Check(Bytes, Clamped));

    /* The lower half moves up by a quarter, over a part of itself. */
    Run("float-blit-overlap");
    Clear(A, High);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, SIZE, SIZE / 4);
    Clear(A, Other);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, A->Framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, A->Framebuffer);
    glBlitFramebuffer(0, 0, SIZE, SIZE / 2, 0, SIZE / 4, SIZE, SIZE * 3 / 4,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    Result("float-blit-overlap", CheckRows(A, 0, SIZE / 2, Other) && CheckRows(A, SIZE / 2, SIZE, High));

    Run("float-blit-scissor");
    Clear(A, High);
    Clear(B, Other);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, A->Framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, B->Framebuffer);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, SIZE, SIZE / 2);
    glBlitFramebuffer(0, 0, SIZE, SIZE, 0, 0, SIZE, SIZE, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glDisable(GL_SCISSOR_TEST);
    Result("float-blit-scissor", CheckRows(B, 0, SIZE / 2, High) && CheckRows(B, SIZE / 2, SIZE, Other));

    /* To the window's back buffer and from there to a float image again. */
    Run("float-blit-window");
    Clear(A, High);
    Clear(B, Zero);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, A->Framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glDrawBuffer(GL_BACK);
    glBlitFramebuffer(0, 0, SIZE, SIZE, 0, 0, SIZE, SIZE, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, B->Framebuffer);
    glBlitFramebuffer(0, 0, SIZE, SIZE, 0, 0, SIZE, SIZE, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    Result("float-blit-window", Check(B, Clamped));
}

/* Value i of Count distinct values whose sum is 1. */
static void SetShare(float Share[4], int i, int Count)
{
    int c;

    for (c = 0; c < 4; ++c)
        Share[c] = 2.0f * (float)(i + 1) / (float)(Count * (Count + 1));
}

/* The reported limits have to be usable by one program. */
static void RunLimitCases(const TARGET *Sum, GLint Units, GLint Blocks)
{
    static const float Zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    static const float One[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    char Source[4096], Name[16];
    GLuint Program, Buffer, Texture;
    float Share[4];
    int i, Length;

    Run("limit-uniform-blocks");
    if (Blocks < 1 || Blocks > 16)
    {
        Result("limit-uniform-blocks", FALSE);
        return;
    }
    Length = sprintf(Source, "#version 330 core\nout vec4 Color;\n");
    for (i = 0; i < Blocks; ++i)
        Length += sprintf(Source + Length, "layout(std140) uniform B%d { vec4 v%d; };\n", i, i);
    Length += sprintf(Source + Length, "void main() { Color = vec4(0.0)");
    for (i = 0; i < Blocks; ++i)
        Length += sprintf(Source + Length, " + v%d", i);
    sprintf(Source + Length, "; }\n");
    Program = Link(Source);
    /* Each block adds another value, so that a wrong binding changes the sum of 1. */
    for (i = 0; i < Blocks && Program != 0; ++i)
    {
        SetShare(Share, i, Blocks);
        sprintf(Name, "B%d", i);
        glUniformBlockBinding(Program, glGetUniformBlockIndex(Program, Name), i);
        glGenBuffers(1, &Buffer);
        glBindBuffer(GL_UNIFORM_BUFFER, Buffer);
        glBufferData(GL_UNIFORM_BUFFER, sizeof(Share), Share, GL_STATIC_DRAW);
        glBindBufferBase(GL_UNIFORM_BUFFER, i, Buffer);
    }
    Clear(Sum, Zero);
    Result("limit-uniform-blocks", Draw(Sum, Program) && Check(Sum, One));

    Run("limit-texture-units");
    if (Units < 1 || Units > 32)
    {
        Result("limit-texture-units", FALSE);
        return;
    }
    Length = sprintf(Source, "#version 330 core\nout vec4 Color;\n");
    for (i = 0; i < Units; ++i)
        Length += sprintf(Source + Length, "uniform sampler2D t%d;\n", i);
    Length += sprintf(Source + Length, "void main() { Color = vec4(0.0)");
    for (i = 0; i < Units; ++i)
        Length += sprintf(Source + Length, " + texelFetch(t%d, ivec2(0), 0)", i);
    sprintf(Source + Length, "; }\n");
    Program = Link(Source);
    if (Program != 0)
        glUseProgram(Program);
    for (i = 0; i < Units && Program != 0; ++i)
    {
        SetShare(Share, i, Units);
        glActiveTexture(GL_TEXTURE0 + i);
        glGenTextures(1, &Texture);
        glBindTexture(GL_TEXTURE_2D, Texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, NULL);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, Share);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        sprintf(Name, "t%d", i);
        glUniform1i(glGetUniformLocation(Program, Name), i);
    }
    glActiveTexture(GL_TEXTURE0);
    Clear(Sum, Zero);
    Result("limit-texture-units", Draw(Sum, Program) && Check(Sum, One));
}

#define DRAWS 200

typedef struct
{
    HDC Dc;
    HGLRC Context;
    HANDLE Start;
    GLuint Program, Positions, Colors[2];
    int Index;
    BOOL Passed;
} WORKER;

/* Byte colors are converted into the scratch buffer of the drawing context. */
static DWORD WINAPI DrawThread(void *Argument)
{
    static const float Expected[2][4] = {{1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}};
    static float Pixels[2][SIZE * SIZE * 4];
    WORKER *W = Argument;
    float *Own = Pixels[W->Index];
    GLuint Array, Framebuffer, Texture;
    int i, j;

    if (!wglMake(W->Dc, W->Context))
        return 0;
    glGenVertexArrays(1, &Array);
    glBindVertexArray(Array);
    glBindBuffer(GL_ARRAY_BUFFER, W->Positions);
    glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, NULL);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, W->Colors[W->Index]);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, 1, 0, NULL);
    glEnableVertexAttribArray(1);
    glGenTextures(1, &Texture);
    glBindTexture(GL_TEXTURE_2D, Texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIZE, SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &Framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, Framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, Texture, 0);
    glViewport(0, 0, SIZE, SIZE);
    glUseProgram(W->Program);
    WaitForSingleObject(W->Start, INFINITE);

    W->Passed = TRUE;
    for (i = 0; i < DRAWS && W->Passed; ++i)
    {
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_FLOAT, Own);
        for (j = 0; j < SIZE * SIZE * 4; ++j)
        {
            if (!(fabsf(Own[j] - Expected[W->Index][j % 4]) <= 0.005f))
                W->Passed = FALSE;
        }
    }
    if (glGetError() != GL_NO_ERROR)
        W->Passed = FALSE;
    wglMake(NULL, NULL);
    return 0;
}

/* Two contexts that share objects draw at the same time on two threads. */
static void RunThreadCase(int PixelFormat, const PIXELFORMATDESCRIPTOR *Format, HGLRC Main)
{
    static const float Positions[6] = {-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};
    static const unsigned char Colors[2][12] =
    {
        {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255},
        {0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255},
    };
    static const int Attributes[] = {0x2091, 3, 0x2092, 3, 0x9126, 1, 0};
    WORKER Workers[2];
    HANDLE Threads[2] = {NULL, NULL}, Start;
    HWND Windows[2] = {NULL, NULL};
    GLuint Program, Buffers[3];
    BOOL Passed = TRUE;
    int i;

    Run("shared-contexts-two-threads");
    Program = LinkPair("#version 330 core\n"
                       "layout(location = 0) in vec2 Position;\n"
                       "layout(location = 1) in vec4 Value;\n"
                       "out vec4 V;\n"
                       "void main() { V = Value; gl_Position = vec4(Position, 0.0, 1.0); }\n",
                       "#version 330 core\n"
                       "in vec4 V;\n"
                       "out vec4 Color;\n"
                       "void main() { Color = V; }\n");
    glGenBuffers(3, Buffers);
    glBindBuffer(GL_ARRAY_BUFFER, Buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, sizeof(Positions), Positions, GL_STATIC_DRAW);
    for (i = 0; i < 2; ++i)
    {
        glBindBuffer(GL_ARRAY_BUFFER, Buffers[1 + i]);
        glBufferData(GL_ARRAY_BUFFER, sizeof(Colors[i]), Colors[i], GL_STATIC_DRAW);
    }
    glFinish();

    Start = CreateEventA(NULL, TRUE, FALSE, NULL);
    for (i = 0; i < 2; ++i)
    {
        ZeroMemory(&Workers[i], sizeof(Workers[i]));
        /* WGL gives each thread its own device context. */
        Windows[i] = CreateWindowA("static", "ps4ogltest", WS_POPUP, 0, 0, SIZE, SIZE, NULL, NULL, NULL, NULL);
        Workers[i].Dc = GetDC(Windows[i]);
        SetPixelFormat(Workers[i].Dc, PixelFormat, Format);
        Workers[i].Start = Start;
        Workers[i].Program = Program;
        Workers[i].Positions = Buffers[0];
        Workers[i].Colors[0] = Buffers[1];
        Workers[i].Colors[1] = Buffers[2];
        Workers[i].Index = i;
        Workers[i].Context = wglCreateShared(Workers[i].Dc, Main, Attributes);
        if (Workers[i].Context != NULL && Program != 0)
            Threads[i] = CreateThread(NULL, 0, DrawThread, &Workers[i], 0, NULL);
        Passed = Passed && Threads[i] != NULL;
    }
    SetEvent(Start);
    for (i = 0; i < 2; ++i)
    {
        if (Threads[i] == NULL)
            continue;
        /* A thread that never ends is a hang, which gpu-session.py detects by the silence. */
        WaitForSingleObject(Threads[i], INFINITE);
        CloseHandle(Threads[i]);
        Passed = Passed && Workers[i].Passed;
    }
    for (i = 0; i < 2; ++i)
    {
        if (Workers[i].Context != NULL)
            wglDelete(Workers[i].Context);
        ReleaseDC(Windows[i], Workers[i].Dc);
        DestroyWindow(Windows[i]);
    }
    CloseHandle(Start);
    Result("shared-contexts-two-threads", Passed);
}

static void RunCases(GLint Units, GLint Blocks)
{
    static const float Zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    static const float High[4] = {4.0f, -2.0f, 0.5f, 1.5f};
    static const float Other[4] = {0.25f, 8.0f, -1.0f, 1.0f};
    static const float Drawn[4] = {3.0f, 0.25f, -1.0f, 2.0f};
    static const float Twice[4] = {6.0f, 0.5f, -2.0f, 4.0f};
    static const float Scaled[4] = {0.75f, 0.0625f, 0.0f, 0.5f};
    static const float Clamped[4] = {1.0f, 0.0f, 0.5f, 1.0f};
    char Locals[4096];
    TARGET A, B, Small, Bytes;
    GLuint Constant, Sample, Array = 0;
    int i, Length;
    BOOL Ok;

    /* The watchdog counts from here, so the setup belongs to the first case. */
    Run("rgba16f-complete");
    glGenVertexArrays(1, &Array);
    glBindVertexArray(Array);
    Constant = Link("#version 330 core\n"
                    "out vec4 Color;\n"
                    "void main() { Color = vec4(3.0, 0.25, -1.0, 2.0); }\n");
    Sample = Link("#version 330 core\n"
                  "uniform sampler2D Image;\n"
                  "out vec4 Color;\n"
                  "void main() { Color = texture(Image, gl_FragCoord.xy / 32.0) * 0.25; }\n");

    Ok = CreateTarget(&A, GL_RGBA16F, SIZE, SIZE);
    Result("rgba16f-complete", Ok);
    Run("rgba32f-complete");
    Result("rgba32f-complete", CreateTarget(&B, GL_RGBA32F, SIZE, SIZE));
    Run("rgba16f-small-complete");
    Result("rgba16f-small-complete", CreateTarget(&Small, GL_RGBA16F, SIZE / 2, SIZE / 2));
    Run("rgba8-complete");
    Result("rgba8-complete", CreateTarget(&Bytes, GL_RGBA8, SIZE, SIZE));

    Run("rgba16f-clear");
    Clear(&A, High);
    Result("rgba16f-clear", Check(&A, High));
    Run("rgba32f-clear");
    Clear(&B, High);
    Result("rgba32f-clear", Check(&B, High));

    Run("rgba16f-draw");
    Ok = Draw(&A, Constant);
    Result("rgba16f-draw", Ok && Check(&A, Drawn));

    Run("rgba16f-blend");
    Clear(&A, Zero);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    Ok = Draw(&A, Constant) && Draw(&A, Constant);
    glDisable(GL_BLEND);
    Result("rgba16f-blend", Ok && Check(&A, Twice));

    Run("rgba16f-sampling");
    Clear(&A, Drawn);
    Clear(&Bytes, Zero);
    glBindTexture(GL_TEXTURE_2D, A.Texture);
    Ok = Draw(&Bytes, Sample);
    Result("rgba16f-sampling", Ok && Check(&Bytes, Scaled));

    Run("float-blit-half");
    Clear(&A, High);
    Clear(&Small, Zero);
    Blit(&A, &Small, FALSE, GL_LINEAR);
    Result("float-blit-half", Check(&Small, High));

    Run("float-blit-double");
    Clear(&A, Zero);
    Blit(&Small, &A, FALSE, GL_LINEAR);
    Result("float-blit-double", Check(&A, High));

    Run("float-blit-to-rgba8");
    Clear(&Bytes, Zero);
    Blit(&A, &Bytes, FALSE, GL_NEAREST);
    Result("float-blit-to-rgba8", Check(&Bytes, Clamped));

    Run("float-blit-flip");
    Clear(&A, High);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, SIZE, SIZE / 2);
    Clear(&A, Other);
    glDisable(GL_SCISSOR_TEST);
    Clear(&B, Zero);
    Blit(&A, &B, TRUE, GL_NEAREST);
    Result("float-blit-flip", CheckRows(&B, 0, SIZE / 2, High) && CheckRows(&B, SIZE / 2, SIZE, Other));

    Run("shader-40-locals");
    /* Every initialized local used to keep its temporaries. */
    Length = sprintf(Locals, "#version 330 core\nout vec4 Color;\nvoid main() {\n"
                     "  vec4 a0 = vec4(gl_FragCoord.w);\n");
    for (i = 1; i < 40; ++i)
        Length += sprintf(Locals + Length, "  vec4 a%d = a%d + vec4(gl_FragCoord.w) * 2.0;\n", i, i - 1);
    sprintf(Locals + Length, "  Color = a39 / 79.0;\n}\n");
    Clear(&Bytes, Zero);
    Ok = Draw(&Bytes, Link(Locals));
    {
        static const float One[4] = {1.0f, 1.0f, 1.0f, 1.0f};

        Result("shader-40-locals", Ok && Check(&Bytes, One));
    }

    RunFormatCases();
    RunCopyCases(&A, &B, &Bytes);
    /* A float target keeps a wrong sum above 1 visible. */
    RunLimitCases(&B, Units, Blocks);
}

static BOOL LoadFunctions(HMODULE Module, PROC (WINAPI *GetProcAddressGl)(LPCSTR))
{
    BOOL Loaded = TRUE;

#define LOAD_EXPORT(Return, Name, Arguments) \
    gl##Name = (void *)GetProcAddress(Module, "gl" #Name); \
    if (gl##Name == NULL) { Print("FATAL: no gl" #Name); Loaded = FALSE; }
#define LOAD_EXTENSION(Return, Name, Arguments) \
    gl##Name = (void *)GetProcAddressGl("gl" #Name); \
    if (gl##Name == NULL) { Print("FATAL: no gl" #Name); Loaded = FALSE; }
    GL11_FUNCTIONS(LOAD_EXPORT)
    GL_EXTENSION_FUNCTIONS(LOAD_EXTENSION)
    return Loaded;
}

int main(void)
{
    typedef HGLRC (WINAPI *CREATE_CONTEXT)(HDC);
    typedef BOOL (WINAPI *MAKE_CURRENT)(HDC, HGLRC);
    typedef BOOL (WINAPI *DELETE_CONTEXT)(HGLRC);
    typedef PROC (WINAPI *GET_PROC)(LPCSTR);
    typedef HGLRC (WINAPI *CREATE_ATTRIBS)(HDC, HGLRC, const int *);
    static const int Attributes[] = {0x2091, 3, 0x2092, 3, 0x9126, 1, 0};
    PIXELFORMATDESCRIPTOR Format;
    CREATE_CONTEXT Create;
    MAKE_CURRENT MakeCurrent;
    DELETE_CONTEXT Delete;
    CREATE_ATTRIBS CreateAttribs;
    GET_PROC GetProc;
    HMODULE Module;
    HGLRC Legacy, Core = NULL;
    HWND Window;
    HDC Dc;
    GLint Units = 0, Blocks = 0;
    int PixelFormat;

    CreateDirectoryA("C:\\PS4-Tests", NULL);
    Log = CreateFileA("C:\\PS4-Tests\\ps4ogltest-" ARCH ".log", FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                      OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    Module = LoadLibraryA("opengl32.dll");
    if (Module == NULL)
    {
        Print("FATAL: no opengl32.dll");
        return 2;
    }
    Create = (CREATE_CONTEXT)(void *)GetProcAddress(Module, "wglCreateContext");
    MakeCurrent = (MAKE_CURRENT)(void *)GetProcAddress(Module, "wglMakeCurrent");
    Delete = (DELETE_CONTEXT)(void *)GetProcAddress(Module, "wglDeleteContext");
    GetProc = (GET_PROC)(void *)GetProcAddress(Module, "wglGetProcAddress");
    Window = CreateWindowA("static", "ps4ogltest", WS_POPUP, 0, 0, SIZE, SIZE, NULL, NULL, NULL, NULL);
    Dc = GetDC(Window);
    ZeroMemory(&Format, sizeof(Format));
    Format.nSize = sizeof(Format);
    Format.nVersion = 1;
    Format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    Format.iPixelType = PFD_TYPE_RGBA;
    Format.cColorBits = 32;
    PixelFormat = ChoosePixelFormat(Dc, &Format);
    if (!Create || !MakeCurrent || !Delete || !GetProc || !PixelFormat ||
        !SetPixelFormat(Dc, PixelFormat, &Format) || (Legacy = Create(Dc)) == NULL || !MakeCurrent(Dc, Legacy))
    {
        Print("FATAL: no OpenGL context");
        return 2;
    }
    CreateAttribs = (CREATE_ATTRIBS)(void *)GetProc("wglCreateContextAttribsARB");
    if (CreateAttribs != NULL)
        Core = CreateAttribs(Dc, NULL, Attributes);
    if (Core == NULL || !MakeCurrent(Dc, Core))
    {
        Print("FATAL: no OpenGL 3.3 core context");
        return 2;
    }
    Delete(Legacy);
    if (!LoadFunctions(Module, GetProc))
        return 2;
    Print("ps4ogltest " ARCH ", ps4ogl.dll %s", GetModuleHandleA("ps4ogl.dll") ? "loaded" :
          "NOT loaded: the results are not those of the PS4 driver");
    Print("INFO %s, %s, %s", glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION));
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &Units);
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_BLOCKS, &Blocks);
    Print("INFO %d texture units, %d uniform blocks", Units, Blocks);
    wglMake = MakeCurrent;
    wglDelete = Delete;
    wglCreateShared = CreateAttribs;
    CloseHandle(CreateThread(NULL, 0, Watchdog, NULL, 0, NULL));
    RunCases(Units, Blocks);
    RunThreadCase(PixelFormat, &Format, Core);
    Print("%u of %u cases failed", Failed, Total);
    MakeCurrent(NULL, NULL);
    Delete(Core);
    ReleaseDC(Window, Dc);
    DestroyWindow(Window);
    return Failed != 0;
}
