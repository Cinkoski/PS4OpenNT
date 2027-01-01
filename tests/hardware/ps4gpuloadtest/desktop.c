/*
 * PROJECT:     PS4OpenNT desktop load test
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Windows, the picture on the screen, and the scenes that draw with GDI
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#include "load.h"

#include <stdio.h>
#include <stdlib.h>

enum { BLOCK = 16, SETTLE = 1000, IDLE_TIME = 5000 };

/* What WM_PAINT shows: the rows of Picture from Top on. */
typedef struct { const PICTURE *Picture; int Top; } CONTENT;

BOOL ScreenReadable;
static HRESULT (WINAPI *Flush)(void);
static PICTURE Screen; /* The last capture. */

BOOL CreatePicture(PICTURE *Picture, int Width, int Height)
{
    BITMAPINFO Info;

    ZeroMemory(&Info, sizeof(Info));
    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = Width;
    Info.bmiHeader.biHeight = -Height;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    Picture->Width = Width;
    Picture->Height = Height;
    Picture->Dc = CreateCompatibleDC(NULL);
    Picture->Bitmap = CreateDIBSection(NULL, &Info, DIB_RGB_COLORS, (void **)&Picture->Bits, NULL, 0);
    if (Picture->Dc == NULL || Picture->Bitmap == NULL)
        return FALSE;
    SelectObject(Picture->Dc, Picture->Bitmap);
    return TRUE;
}

void DeletePicture(PICTURE *Picture)
{
    if (Picture->Dc != NULL)
        DeleteDC(Picture->Dc);
    if (Picture->Bitmap != NULL)
        DeleteObject(Picture->Bitmap);
    ZeroMemory(Picture, sizeof(*Picture));
}

static void FillPattern(PICTURE *Picture, UINT Seed)
{
    int x, y;

    for (y = 0; y < Picture->Height; ++y)
        for (x = 0; x < Picture->Width; ++x)
            Picture->Bits[y * Picture->Width + x] =
                (((UINT)(y / BLOCK) * 1024 + (UINT)(x / BLOCK) + Seed * 0x100000) * 0x9e3779b1U) >> 8;
}

UINT Compare(const PICTURE *Expected, const void *Bits, UINT Pitch, UINT Tolerance, char *Text, UINT Size)
{
    UINT Bad = 0;
    int x, y, Shift;

    for (y = 0; y < Expected->Height; ++y)
        for (x = 0; x < Expected->Width; ++x)
        {
            const DWORD Got = ((const DWORD *)((const BYTE *)Bits + y * Pitch))[x] & 0xffffffUL;
            const DWORD Want = Expected->Bits[y * Expected->Width + x] & 0xffffffUL;

            if (Got == Want)
                continue;
            for (Shift = 0; Shift < 24; Shift += 8)
                if (abs((int)(Got >> Shift & 255) - (int)(Want >> Shift & 255)) > (int)Tolerance)
                    break;
            if (Shift < 24 && Bad++ == 0)
                _snprintf(Text, Size, "first (%d, %d) is %06lx, expected %06lx", x, y, Got, Want);
        }
    return Bad;
}

/* Waits for the next picture of the desktop compositor. */
static void WaitForComposition(void)
{
    if (Flush == NULL || FAILED(Flush()))
        Sleep(16);
}

static void HandleMessages(void)
{
    MSG Message;

    while (PeekMessageA(&Message, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&Message);
        DispatchMessageA(&Message);
    }
}

static LRESULT CALLBACK WindowProc(HWND Window, UINT Message, WPARAM Wide, LPARAM Long)
{
    if (Message == WM_PAINT)
    {
        const CONTENT *Content = (const CONTENT *)GetWindowLongPtrA(Window, GWLP_USERDATA);
        PAINTSTRUCT Paint;

        BeginPaint(Window, &Paint);
        if (Content != NULL)
            BitBlt(Paint.hdc, Paint.rcPaint.left, Paint.rcPaint.top, Paint.rcPaint.right - Paint.rcPaint.left,
                   Paint.rcPaint.bottom - Paint.rcPaint.top, Content->Picture->Dc, Paint.rcPaint.left,
                   Paint.rcPaint.top + Content->Top, SRCCOPY);
        EndPaint(Window, &Paint);
        return 0;
    }
    if (Message == WM_ERASEBKGND)
        return 1;
    return DefWindowProcA(Window, Message, Wide, Long);
}

HWND OpenWindow(const char *Title, int Width, int Height)
{
    static ATOM Class;
    HWND Window;

    if (Class == 0)
    {
        WNDCLASSA Description;

        ZeroMemory(&Description, sizeof(Description));
        Description.lpfnWndProc = WindowProc;
        Description.hInstance = GetModuleHandleA(NULL);
        Description.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
        Description.lpszClassName = "ps4gpuloadtest";
        Class = RegisterClassA(&Description);
    }
    Window = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "ps4gpuloadtest", Title, WS_POPUP,
                             (GetSystemMetrics(SM_CXSCREEN) - Width) / 2, (GetSystemMetrics(SM_CYSCREEN) - Height) / 2,
                             Width, Height, NULL, NULL, GetModuleHandleA(NULL), NULL);
    return Window;
}

static void Show(HWND Window, CONTENT *Content)
{
    SetWindowLongPtrA(Window, GWLP_USERDATA, (LONG_PTR)Content);
    SetWindowPos(Window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(Window);
}

/* Copies what the screen shows at the place of the window. */
static BOOL Capture(HWND Window, int Width, int Height)
{
    POINT Origin = {0, 0};
    HDC Dc;
    BOOL Copied;

    if (Screen.Width != Width || Screen.Height != Height)
    {
        DeletePicture(&Screen);
        if (!CreatePicture(&Screen, Width, Height))
            return FALSE;
    }
    ClientToScreen(Window, &Origin);
    Dc = GetDC(NULL);
    Copied = Dc != NULL && BitBlt(Screen.Dc, 0, 0, Width, Height, Dc, Origin.x, Origin.y, SRCCOPY);
    GdiFlush();
    if (Dc != NULL)
        ReleaseDC(NULL, Dc);
    return Copied;
}

/* The compositor may need some frames, so the picture has a second to become right. */
static UINT WaitForScreen(HWND Window, const PICTURE *Expected, char *Text, UINT Size)
{
    const double Begun = Now();
    UINT Bad;

    do
    {
        HandleMessages();
        WaitForComposition();
        if (!Capture(Window, Expected->Width, Expected->Height))
        {
            _snprintf(Text, Size, "reading the screen failed, error %lu", GetLastError());
            return ~0U;
        }
        /* The screen may have less than eight bits per channel. */
        Bad = Compare(Expected, Screen.Bits, Screen.Width * 4, 8, Text, Size);
    } while (Bad != 0 && Now() - Begun < SETTLE);
    return Bad;
}

void CheckScreen(SCENE *Scene, HWND Window, const PICTURE *Expected)
{
    char Text[160] = "";
    UINT Bad;

    if (!ScreenReadable || Scene->ScreenError[0] != 0)
        return;
    Bad = WaitForScreen(Window, Expected, Text, sizeof(Text) - 1);
    if (Bad == 0)
        ++Scene->ScreenChecks;
    else if (Bad == ~0U)
        _snprintf(Scene->ScreenError, sizeof(Scene->ScreenError) - 1, "%s", Text);
    else
        _snprintf(Scene->ScreenError, sizeof(Scene->ScreenError) - 1, "%u wrong pixels in frame %u, %s", Bad,
                  Scene->Frames, Text);
}

/* Finds out if the screen can be read at all: a compositor can leave GDI with one color. */
BOOL PrepareDesktop(void)
{
    HMODULE Module = LoadLibraryA("dwmapi.dll");
    HDESK Input = OpenInputDesktop(0, FALSE, GENERIC_READ);
    char Name[64] = "none", Text[160] = "";
    CONTENT Content;
    PICTURE Picture;
    HWND Window;
    UINT Bad;
    int i;

    SetProcessDPIAware();
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    Flush = Module ? (HRESULT (WINAPI *)(void))(void *)GetProcAddress(Module, "DwmFlush") : NULL;
    if (Flush != NULL && FAILED(Flush()))
        Flush = NULL;
    Print("Screen: %d x %d, %s", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
          Flush ? "composited" : "no compositor");

    if (Input != NULL)
    {
        GetUserObjectInformationA(Input, UOI_NAME, Name, sizeof(Name), NULL);
        CloseDesktop(Input);
    }
    if (lstrcmpiA(Name, "Default") != 0)
    {
        Print("The screen shows the desktop \"%s\", not that of the user: screen checks are skipped", Name);
        return TRUE;
    }

    ZeroMemory(&Picture, sizeof(Picture));
    Window = OpenWindow("ps4gpuloadtest", 256, 256);
    if (Window == NULL || !CreatePicture(&Picture, 256, 256))
    {
        Print("FATAL: no window, error %lu", GetLastError());
        DeletePicture(&Picture);
        return FALSE;
    }
    FillPattern(&Picture, 0);
    Content.Picture = &Picture;
    Content.Top = 0;
    Show(Window, &Content);
    for (i = 0; i < 3 && (Bad = WaitForScreen(Window, &Picture, Text, sizeof(Text) - 1)) != 0; ++i)
        ;
    if (Bad == ~0U)
        Print("Screen checks are skipped: %s", Text);
    else
    {
        for (i = 1; i < 256 * 256 && Screen.Bits[i] == Screen.Bits[0]; ++i)
            ;
        ScreenReadable = i < 256 * 256;
        if (!ScreenReadable)
            Print("Screen checks are skipped: every pixel reads as %06lx", Screen.Bits[0] & 0xffffffUL);
    }
    DestroyWindow(Window);
    DeletePicture(&Picture);
    return TRUE;
}

/* The size of the large window that the scenes below use. */
static void StageSize(int *Width, int *Height)
{
    *Width = min(1280, GetSystemMetrics(SM_CXSCREEN));
    *Height = min(720, GetSystemMetrics(SM_CYSCREEN));
}

/* A position that goes up to Range and back. */
static int Bounce(UINT Distance, int Range)
{
    const int At = Range > 0 ? (int)(Distance % (2 * (UINT)Range)) : 0;

    return At < Range ? At : 2 * Range - At;
}

/* Nothing happens for five seconds, then the window changes and must appear at once. */
void Idle(SCENE *Scene)
{
    PICTURE Picture = {0};
    CONTENT Content = {&Picture, 0};
    HWND Window;
    int Width, Height;

    StageSize(&Width, &Height);
    Window = OpenWindow("ps4gpuloadtest idle", Width, Height);
    if (Window == NULL || !CreatePicture(&Picture, Width, Height))
    {
        SceneError(Scene, "no window, error %lu", GetLastError());
        goto Done;
    }
    FillPattern(&Picture, 0);
    Show(Window, &Content);
    while (Scene->Error[0] == 0 && Now() - Scene->Begun < Scene->Milliseconds)
    {
        double Begun;

        MsgWaitForMultipleObjects(0, NULL, FALSE, 250, QS_ALLINPUT);
        HandleMessages();
        if (!CheckDue(Scene, min(IDLE_TIME, Scene->Milliseconds / 2)))
            continue;
        CheckScreen(Scene, Window, &Picture); /* Still there after the pause? */
        FillPattern(&Picture, Scene->Frames + 1);
        Begun = Now();
        InvalidateRect(Window, NULL, FALSE);
        UpdateWindow(Window);
        WaitForComposition();
        WaitForComposition();
        Scene->LastFrame = Begun; /* So the pause is not part of the longest frame. */
        NextFrame(Scene);
        if (Scene->Longest > SETTLE)
            SceneError(Scene, "a new picture took %.0f ms after a pause", Scene->Longest);
        CheckScreen(Scene, Window, &Picture);
    }
Done:
    if (Window != NULL)
        DestroyWindow(Window);
    DeletePicture(&Picture);
}

/* One window moves over another, as with "show window contents while dragging". */
void WindowDrag(SCENE *Scene)
{
    PICTURE Back = {0}, Front = {0}, Expected = {0};
    CONTENT BackContent = {&Back, 0}, FrontContent = {&Front, 0};
    HWND BackWindow, FrontWindow = NULL;
    POINT Origin = {0, 0};
    int Width, Height, x = 0, y = 0;

    StageSize(&Width, &Height);
    BackWindow = OpenWindow("ps4gpuloadtest background", Width, Height);
    FrontWindow = OpenWindow("ps4gpuloadtest drag", Width / 3, Height / 3);
    if (BackWindow == NULL || FrontWindow == NULL || !CreatePicture(&Back, Width, Height) ||
        !CreatePicture(&Front, Width / 3, Height / 3) || !CreatePicture(&Expected, Width, Height))
    {
        SceneError(Scene, "no window, error %lu", GetLastError());
        goto Done;
    }
    FillPattern(&Back, 1);
    FillPattern(&Front, 2);
    Show(BackWindow, &BackContent);
    Show(FrontWindow, &FrontContent);
    ClientToScreen(BackWindow, &Origin);
    while (NextFrame(Scene))
    {
        x = Bounce(Scene->Frames * 7, Width - Front.Width);
        y = Bounce(Scene->Frames * 4, Height - Front.Height);
        if (!SetWindowPos(FrontWindow, NULL, Origin.x + x, Origin.y + y, 0, 0,
                          SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE))
        {
            SceneError(Scene, "SetWindowPos failed, error %lu", GetLastError());
            break;
        }
        HandleMessages();
        WaitForComposition();
        if (CheckDue(Scene, 1000))
        {
            const double Begun = Now();

            BitBlt(Expected.Dc, 0, 0, Width, Height, Back.Dc, 0, 0, SRCCOPY);
            BitBlt(Expected.Dc, x, y, Front.Width, Front.Height, Front.Dc, 0, 0, SRCCOPY);
            GdiFlush();
            CheckScreen(Scene, BackWindow, &Expected);
            CheckDone(Scene, Begun);
        }
    }
Done:
    if (FrontWindow != NULL)
        DestroyWindow(FrontWindow);
    if (BackWindow != NULL)
        DestroyWindow(BackWindow);
    DeletePicture(&Back);
    DeletePicture(&Front);
    DeletePicture(&Expected);
}

/* Text over colored blocks scrolls as in a classic editor: the window copies itself. */
void Scroll(SCENE *Scene)
{
    PICTURE Document = {0}, Expected = {0};
    CONTENT Content = {&Document, 0};
    HWND Window;
    int Width, Height, i;

    StageSize(&Width, &Height);
    Window = OpenWindow("ps4gpuloadtest scroll", Width, Height);
    if (Window == NULL || !CreatePicture(&Document, Width, Height * 4) || !CreatePicture(&Expected, Width, Height))
    {
        SceneError(Scene, "no window, error %lu", GetLastError());
        goto Done;
    }
    FillPattern(&Document, 3);
    SelectObject(Document.Dc, GetStockObject(DEFAULT_GUI_FONT));
    for (i = 0; i * 20 < Document.Height; ++i)
    {
        char Line[96];
        const int Length = _snprintf(Line, sizeof(Line), "%4d  The quick brown fox jumps over the lazy dog", i + 1);

        TextOutA(Document.Dc, 8 + i * 37 % (Width / 2), i * 20, Line, Length);
    }
    GdiFlush();
    Show(Window, &Content);
    while (NextFrame(Scene))
    {
        const int Top = Bounce(Scene->Frames * 5, Document.Height - Height), Old = Content.Top;

        Content.Top = Top;
        if (ScrollWindowEx(Window, 0, Old - Top, NULL, NULL, NULL, NULL, SW_INVALIDATE) == ERROR)
        {
            SceneError(Scene, "ScrollWindowEx failed, error %lu", GetLastError());
            break;
        }
        UpdateWindow(Window);
        HandleMessages();
        WaitForComposition();
        if (CheckDue(Scene, 1000))
        {
            const double Begun = Now();

            BitBlt(Expected.Dc, 0, 0, Width, Height, Document.Dc, 0, Top, SRCCOPY);
            GdiFlush();
            CheckScreen(Scene, Window, &Expected);
            CheckDone(Scene, Begun);
        }
    }
Done:
    if (Window != NULL)
        DestroyWindow(Window);
    DeletePicture(&Document);
    DeletePicture(&Expected);
}
