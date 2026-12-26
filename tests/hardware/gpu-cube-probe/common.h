/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef GPU_CUBE_PROBE_COMMON_H
#define GPU_CUBE_PROBE_COMMON_H

#include <windows.h>

#define CUBE_WIDTH        640
#define CUBE_HEIGHT       480
#define CUBE_DURATION_MS  3000
#define CUBE_VERTEX_COUNT 36

typedef struct
{
    FLOAT Position[4];
    FLOAT Color[4];
} CUBE_CLIP_VERTEX;

typedef struct
{
    FLOAT X;
    FLOAT Y;
    FLOAT Z;
    FLOAT Rhw;
    DWORD Color;
} CUBE_LEGACY_VERTEX;

typedef struct
{
    const char *Api;
    const char *Stage;
    HRESULT Status;
    UINT Frames;
    DWORD Elapsed;
    UINT NonBlackSamples;
    UINT TotalSamples;
    UINT NonBlackScreenSamples;
    UINT TotalScreenSamples;
    UINT FeatureLevel;
} CUBE_RESULT;

typedef BOOL (*CUBE_BACKEND)(HWND Window, CUBE_RESULT *Result);

BOOL CubeRunBackend(const char *Api, CUBE_BACKEND Backend);
BOOL CubeCreateWindow(HWND *Window, CUBE_RESULT *Result);
VOID CubeDestroyWindow(HWND Window);
BOOL CubePumpMessages(VOID);
BOOL CubeFail(CUBE_RESULT *Result, const char *Stage, HRESULT Status);
VOID CubeBuildClipVertices(CUBE_CLIP_VERTEX *Vertices, DWORD Elapsed);
VOID CubeBuildLegacyVertices(CUBE_LEGACY_VERTEX *Vertices, DWORD Elapsed);
BOOL CubeLoopShouldContinue(CUBE_RESULT *Result, DWORD Start, DWORD *Elapsed);
VOID CubePrintResult(const CUBE_RESULT *Result);
BOOL CubeVerifyScreen(HWND Window, CUBE_RESULT *Result);

#endif
