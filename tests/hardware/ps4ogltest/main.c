/*
 * PROJECT:     PS4OpenNT OpenGL hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Float framebuffers, float blits and shaders with many locals
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#include <windows.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>

#ifdef _WIN64
#define ARCH "x64"
#else
#define ARCH "x86"
#endif

#define SIZE 32

/* Declared here so that the test does not depend on the GL headers of the SDK. */
typedef unsigned int GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef float GLfloat;
typedef char GLchar;

#define GL_NO_ERROR                 0
#define GL_TRIANGLES                0x0004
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
    X(void, Enable, (GLenum)) \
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
    X(void, AttachShader, (GLuint, GLuint)) \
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

static HANDLE Log = INVALID_HANDLE_VALUE;
static UINT Failed, Total;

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

static GLuint Link(const char *Fragment)
{
    static const char Vertex[] =
        "#version 330 core\n"
        "void main() {\n"
        "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
        "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
        "}\n";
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

static BOOL Draw(const TARGET *T, GLuint Program)
{
    if (Program == 0)
        return FALSE;
    Bind(T);
    glUseProgram(Program);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return TRUE;
}

static void RunCases(void)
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
    Result("rgba16f framebuffer complete", Ok);
    Result("rgba32f framebuffer complete", CreateTarget(&B, GL_RGBA32F, SIZE, SIZE));
    Result("rgba16f small framebuffer complete", CreateTarget(&Small, GL_RGBA16F, SIZE / 2, SIZE / 2));
    Result("rgba8 framebuffer complete", CreateTarget(&Bytes, GL_RGBA8, SIZE, SIZE));

    Clear(&A, High);
    Result("rgba16f clear", Check(&A, High));
    Clear(&B, High);
    Result("rgba32f clear", Check(&B, High));

    Ok = Draw(&A, Constant);
    Result("rgba16f draw", Ok && Check(&A, Drawn));

    Clear(&A, Zero);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    Ok = Draw(&A, Constant) && Draw(&A, Constant);
    glDisable(GL_BLEND);
    Result("rgba16f additive blend", Ok && Check(&A, Twice));

    Clear(&A, Drawn);
    Clear(&Bytes, Zero);
    glBindTexture(GL_TEXTURE_2D, A.Texture);
    Ok = Draw(&Bytes, Sample);
    Result("rgba16f sampling", Ok && Check(&Bytes, Scaled));

    Clear(&A, High);
    Clear(&Small, Zero);
    Blit(&A, &Small, FALSE, GL_LINEAR);
    Result("float blit half size", Check(&Small, High));

    Clear(&A, Zero);
    Blit(&Small, &A, FALSE, GL_LINEAR);
    Result("float blit double size", Check(&A, High));

    Clear(&Bytes, Zero);
    Blit(&A, &Bytes, FALSE, GL_NEAREST);
    Result("float blit to rgba8", Check(&Bytes, Clamped));

    Clear(&A, High);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, SIZE, SIZE / 2);
    Clear(&A, Other);
    glDisable(GL_SCISSOR_TEST);
    Clear(&B, Zero);
    Blit(&A, &B, TRUE, GL_NEAREST);
    Result("float blit flipped", CheckRows(&B, 0, SIZE / 2, High) && CheckRows(&B, SIZE / 2, SIZE, Other));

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

        Result("shader with 40 locals", Ok && Check(&Bytes, One));
    }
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
    Print("ps4ogltest " ARCH ", %s, %s, %s", glGetString(GL_VENDOR), glGetString(GL_RENDERER),
          glGetString(GL_VERSION));
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &Units);
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_BLOCKS, &Blocks);
    Print("INFO %d texture units, %d uniform blocks", Units, Blocks);
    RunCases();
    Print("%u of %u cases failed", Failed, Total);
    MakeCurrent(NULL, NULL);
    Delete(Core);
    ReleaseDC(Window, Dc);
    DestroyWindow(Window);
    return Failed != 0;
}
