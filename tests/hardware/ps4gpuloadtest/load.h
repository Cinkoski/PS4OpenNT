/*
 * PROJECT:     PS4OpenNT desktop load test
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shared declarations
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#pragma once

#include <windows.h>

typedef struct
{
    const char *Name;
    DWORD Milliseconds;
    UINT Frames;            /* Finished frames, moves or scroll steps. */
    UINT Images;            /* Frames that were read back and were right. */
    UINT ScreenChecks;      /* The same for the picture on the screen. */
    BOOL Lost;              /* The device is gone, most likely after a GPU timeout. */
    char Error[256];
    char ScreenError[256];
    /* Times in milliseconds. */
    double Begun, LastFrame, LastCheck, LastReport, Paused, Longest;
    UINT ReportedFrames;
} SCENE;

/* A picture of 0x00RRGGBB pixels, top row first, that GDI can draw to. */
typedef struct
{
    HDC Dc;
    HBITMAP Bitmap;
    DWORD *Bits;
    int Width, Height;
} PICTURE;

/* main.c */
void Print(const char *Format, ...);
double Now(void);
void SceneError(SCENE *Scene, const char *Format, ...);
/* Ends a frame and starts the next one. Returns FALSE when the scene is over. */
BOOL NextFrame(SCENE *Scene);
/* Checks are due once per Interval. The time they take does not count as a slow frame. */
BOOL CheckDue(SCENE *Scene, DWORD Interval);
void CheckDone(SCENE *Scene, double Begun);

/* desktop.c */
extern BOOL ScreenReadable;
BOOL CreatePicture(PICTURE *Picture, int Width, int Height);
void DeletePicture(PICTURE *Picture);
/* A borderless window in the middle of the screen, above all others. */
HWND OpenWindow(const char *Title, int Width, int Height);
void CheckScreen(SCENE *Scene, HWND Window, const PICTURE *Expected);
/* Counts the pixels that differ and describes the first one. */
UINT Compare(const PICTURE *Expected, const void *Bits, UINT Pitch, UINT Tolerance, char *Text, UINT Size);
BOOL PrepareDesktop(void);
void Idle(SCENE *Scene);
void WindowDrag(SCENE *Scene);
void Scroll(SCENE *Scene);

/* direct3d.c */
void Present9(SCENE *Scene);
void Present11(SCENE *Scene);
