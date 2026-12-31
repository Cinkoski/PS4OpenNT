/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Class instances of the linkage cases, also for the host test
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#pragma once

enum { MAX_SLOTS = 8 };

/* The number behind the name of an instance is its first vector in b2 or b5. */
typedef enum { CONSTANT, SUM, LOOP, IMAGE } Kind;
static const char *const ClassNames[] = {"CFixed", "CSum", "CLoop", "CImage"};

typedef struct
{
    const char *Name;       /* NULL: only the application knows the instance. */
    UINT Index;
    Kind Class;
    UINT Buffer, Vector, Texture, Sampler;
} Paint;

static const Paint Paints[] =
{
    {"b2_3", 0, SUM, 2, 3, 0, 0},
    {"b5_0", 0, SUM, 5, 0, 0, 0},
    {"b5_0", 1, SUM, 5, 2, 0, 0},
    {"b5_0", 2, SUM, 5, 4, 0, 0},
    {"b2_5", 0, IMAGE, 2, 5, 0, 0},
    {"b5_10", 0, IMAGE, 5, 10, 2, 1},
    {NULL, 0, CONSTANT, 0, 0, 0, 0},    /* An instance without data has no name. */
    {"b2_6", 0, LOOP, 2, 6, 0, 0},
    {NULL, 0, SUM, 2, 9, 0, 0},
    {NULL, 0, SUM, 5, 14, 0, 0},
    {NULL, 0, IMAGE, 5, 1, 0, 1},
    {NULL, 0, IMAGE, 2, 12, 2, 0},
};

/* Indices of Paints for the 8 slots of a shader. The first two are for pixel shaders. */
static const BYTE PaintSets[][MAX_SLOTS] = {{0, 1, 2, 3, 4, 5, 6, 7}, {10, 6, 1, 9, 11, 8, 5, 0}, {11, 0, 7, 5, 6, 9, 4, 3}};
static const BYTE *const ComputeSet = PaintSets[2];
