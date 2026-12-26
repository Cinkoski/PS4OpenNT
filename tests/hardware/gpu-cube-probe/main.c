/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"

#include <stdio.h>
#include <string.h>

BOOL CubeD3D7(HWND Window, CUBE_RESULT *Result);
BOOL CubeD3D8(HWND Window, CUBE_RESULT *Result);
BOOL CubeD3D9(HWND Window, CUBE_RESULT *Result);
BOOL CubeD3D10(HWND Window, CUBE_RESULT *Result);
BOOL CubeD3D11(HWND Window, CUBE_RESULT *Result);
BOOL CubeD3D12(HWND Window, CUBE_RESULT *Result);
BOOL CubeOpenGL1(HWND Window, CUBE_RESULT *Result);
BOOL CubeOpenGL3(HWND Window, CUBE_RESULT *Result);

typedef struct
{
    const char *Name;
    CUBE_BACKEND Run;
} CUBE_API;

static const CUBE_API CubeApis[] =
{
    {"d3d7", CubeD3D7},
    {"d3d8", CubeD3D8},
    {"d3d9", CubeD3D9},
    {"d3d10", CubeD3D10},
    {"d3d11", CubeD3D11},
    {"d3d12", CubeD3D12},
    {"gl1", CubeOpenGL1},
    {"gl3", CubeOpenGL3},
};

static void CubeUsage(void)
{
    UINT I;

    printf("usage: gpu-cube-probe.exe [all");
    for (I = 0; I < ARRAYSIZE(CubeApis); ++I)
        printf("|%s", CubeApis[I].Name);
    printf("]\n");
}

int main(int Argc, char **Argv)
{
    BOOL Passed = TRUE;
    UINT I;

    if (Argc != 2)
    {
        CubeUsage();
        return 2;
    }
    if (!strcmp(Argv[1], "all"))
    {
        for (I = 0; I < ARRAYSIZE(CubeApis); ++I)
            Passed = CubeRunBackend(CubeApis[I].Name, CubeApis[I].Run) && Passed;
        printf("CUBE_TEST_ALL result=%s failed=%u\n",
               Passed ? "pass" : "fail", Passed ? 0u : 1u);
        return Passed ? 0 : 1;
    }
    for (I = 0; I < ARRAYSIZE(CubeApis); ++I)
    {
        if (!strcmp(Argv[1], CubeApis[I].Name))
            return CubeRunBackend(CubeApis[I].Name, CubeApis[I].Run) ? 0 : 1;
    }
    CubeUsage();
    return 2;
}
