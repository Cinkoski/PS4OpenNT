/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"

#include <stdio.h>

static const WCHAR CubeWindowClass[] = L"gpu-cube-probe-window";
static BOOL CubeWindowClosed;

static LRESULT CALLBACK CubeWindowProc(
    HWND Window,
    UINT Message,
    WPARAM WParam,
    LPARAM LParam)
{
    switch (Message)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT Paint;
        HDC Dc = BeginPaint(Window, &Paint);
        RECT Client;

        if (Dc != NULL)
        {
            GetClientRect(Window, &Client);
            FillRect(Dc, &Client, (HBRUSH)GetStockObject(BLACK_BRUSH));
            EndPaint(Window, &Paint);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(Window);
        return 0;
    case WM_DESTROY:
        CubeWindowClosed = TRUE;
        return 0;
    default:
        return DefWindowProcW(Window, Message, WParam, LParam);
    }
}

BOOL CubeFail(CUBE_RESULT *Result, const char *Stage, HRESULT Status)
{
    Result->Stage = Stage;
    Result->Status = Status;
    return FALSE;
}

BOOL CubeCreateWindow(HWND *Window, CUBE_RESULT *Result)
{
    HINSTANCE Instance = GetModuleHandleW(NULL);
    WNDCLASSW Class = {0};
    RECT Bounds = {0, 0, CUBE_WIDTH, CUBE_HEIGHT};
    WCHAR Title[128];

    *Window = NULL;
    CubeWindowClosed = FALSE;
    Class.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW;
    Class.lpfnWndProc = CubeWindowProc;
    Class.hInstance = Instance;
    Class.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    Class.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    Class.lpszClassName = CubeWindowClass;
    if (!RegisterClassW(&Class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return CubeFail(Result, "register-window", HRESULT_FROM_WIN32(GetLastError()));

    AdjustWindowRect(&Bounds, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);
    _snwprintf(Title, ARRAYSIZE(Title), L"Rotating 3D cube - %S", Result->Api);
    *Window = CreateWindowExW(
        WS_EX_TOPMOST,
        CubeWindowClass,
        Title,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        (GetSystemMetrics(SM_CXSCREEN) - (Bounds.right - Bounds.left)) / 2,
        (GetSystemMetrics(SM_CYSCREEN) - (Bounds.bottom - Bounds.top)) / 2,
        Bounds.right - Bounds.left,
        Bounds.bottom - Bounds.top,
        NULL,
        NULL,
        Instance,
        NULL);
    if (*Window == NULL)
        return CubeFail(Result, "create-window", HRESULT_FROM_WIN32(GetLastError()));

    ShowWindow(*Window, SW_SHOW);
    SetForegroundWindow(*Window);
    UpdateWindow(*Window);
    return TRUE;
}

VOID CubeDestroyWindow(HWND Window)
{
    if (Window != NULL)
        DestroyWindow(Window);
}

BOOL CubePumpMessages(VOID)
{
    MSG Message;

    while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }
    return !CubeWindowClosed;
}

BOOL CubeLoopShouldContinue(CUBE_RESULT *Result, DWORD Start, DWORD *Elapsed)
{
    *Elapsed = GetTickCount() - Start;
    Result->Elapsed = *Elapsed;
    if (*Elapsed >= CUBE_DURATION_MS)
        return FALSE;
    if (CubePumpMessages())
        return TRUE;
    CubeFail(Result, "message-pump", E_ABORT);
    return FALSE;
}

VOID CubePrintResult(const CUBE_RESULT *Result)
{
    printf(
        "CUBE_TEST api=%s result=%s stage=%s hr=0x%08lx "
        "frames=%u elapsed_ms=%lu feature=0x%04x "
        "nonblack_samples=%u/%u screen_samples=%u/%u\n",
        Result->Api,
        Result->Stage == NULL ? "pass" : "fail",
        Result->Stage == NULL ? "complete" : Result->Stage,
        (unsigned long)Result->Status,
        Result->Frames,
        (unsigned long)Result->Elapsed,
        Result->FeatureLevel,
        Result->NonBlackSamples,
        Result->TotalSamples,
        Result->NonBlackScreenSamples,
        Result->TotalScreenSamples);
    fflush(stdout);
}

BOOL CubeVerifyScreen(HWND Window, CUBE_RESULT *Result)
{
    BITMAPINFO BitmapInfo = {0};
    RECT Client = {0};
    POINT Origin = {0, 0};
    HDC Screen = NULL, Memory = NULL;
    HBITMAP Bitmap = NULL, OldBitmap = NULL;
    BYTE *Pixels = NULL;
    UINT X, Y;
    BOOL Success = FALSE;

    Sleep(1000);
    if (!CubePumpMessages() || !GetClientRect(Window, &Client) ||
        !ClientToScreen(Window, &Origin))
        return CubeFail(Result, "screen-window", E_FAIL);
    Screen = GetDC(NULL);
    if (Screen == NULL)
        return CubeFail(Result, "screen-dc", HRESULT_FROM_WIN32(GetLastError()));
    Memory = CreateCompatibleDC(Screen);
    if (Memory == NULL)
    {
        ReleaseDC(NULL, Screen);
        return CubeFail(Result, "screen-memory-dc", HRESULT_FROM_WIN32(GetLastError()));
    }

    BitmapInfo.bmiHeader.biSize = sizeof(BitmapInfo.bmiHeader);
    BitmapInfo.bmiHeader.biWidth = Client.right - Client.left;
    BitmapInfo.bmiHeader.biHeight = -(Client.bottom - Client.top);
    BitmapInfo.bmiHeader.biPlanes = 1;
    BitmapInfo.bmiHeader.biBitCount = 32;
    BitmapInfo.bmiHeader.biCompression = BI_RGB;
    Bitmap = CreateDIBSection(
        Memory, &BitmapInfo, DIB_RGB_COLORS, (void **)&Pixels, NULL, 0);
    if (Bitmap != NULL && Pixels != NULL)
    {
        OldBitmap = (HBITMAP)SelectObject(Memory, Bitmap);
        PatBlt(Memory, 0, 0, Client.right - Client.left,
               Client.bottom - Client.top, BLACKNESS);
        Success = BitBlt(
            Memory,
            0,
            0,
            Client.right - Client.left,
            Client.bottom - Client.top,
            Screen,
            Origin.x,
            Origin.y,
            SRCCOPY | CAPTUREBLT);
        if (Success)
        {
            Result->TotalScreenSamples = 25;
            for (Y = 0; Y < 5; ++Y)
            {
                for (X = 0; X < 5; ++X)
                {
                    const BYTE *Pixel = Pixels +
                        (SIZE_T)((Client.bottom - Client.top - 1) *
                                 (Y + 1) / 6) *
                        (SIZE_T)(Client.right - Client.left) * 4 +
                        (SIZE_T)((Client.right - Client.left - 1) *
                                 (X + 1) / 6) * 4;

                    Result->NonBlackScreenSamples +=
                        Pixel[0] != 0 || Pixel[1] != 0 || Pixel[2] != 0;
                }
            }
            if (Result->NonBlackScreenSamples == 0)
                CubeFail(Result, "screen-black", E_FAIL);
            else
                Result->Status = S_OK;
        }
        else
        {
            CubeFail(
                Result, "screen-capture",
                HRESULT_FROM_WIN32(GetLastError()));
        }
    }
    else
    {
        CubeFail(
            Result, "screen-bitmap",
            HRESULT_FROM_WIN32(GetLastError()));
    }

    if (OldBitmap != NULL)
        SelectObject(Memory, OldBitmap);
    if (Bitmap != NULL)
        DeleteObject(Bitmap);
    if (Memory != NULL)
        DeleteDC(Memory);
    if (Screen != NULL)
        ReleaseDC(NULL, Screen);
    return Result->Stage == NULL;
}

BOOL CubeRunBackend(const char *Api, CUBE_BACKEND Backend)
{
    CUBE_RESULT Result = {0};
    HWND Window = NULL;
    BOOL Passed;

    Result.Api = Api;
    Result.Status = S_OK;
    Passed = CubeCreateWindow(&Window, &Result) &&
             Backend(Window, &Result);
    CubeDestroyWindow(Window);
    CubePrintResult(&Result);
    return Passed;
}
