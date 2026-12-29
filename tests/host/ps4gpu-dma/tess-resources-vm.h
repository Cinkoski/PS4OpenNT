/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Run compiled HS and DS programs on the registers and tables of a WDDM draw
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#pragma once

#include <stdint.h>

enum
{
    TESS_RESOURCES_CBS = 14,
    TESS_RESOURCES_SRVS = 128,
    TESS_RESOURCES_SAMPLERS = 16,
    TESS_RESOURCES_RESULTS = 28,
    TESS_RESOURCES_UNUSED = 0xff
};

/* What a driver takes from a compiled stage: which register each table slot holds. */
typedef struct _TESS_RESOURCES_STAGE
{
    uint32_t Rsrc1, Rsrc2, Bytes;
    uint8_t Cbs[TESS_RESOURCES_CBS], Srvs[TESS_RESOURCES_SRVS], Samplers[TESS_RESOURCES_SAMPLERS];
} TESS_RESOURCES_STAGE;

typedef struct _TESS_RESOURCES_MEMORY
{
    uint64_t Mc;
    void *Cpu;
    uint32_t Bytes;
} TESS_RESOURCES_MEMORY;

/* The results of test_tess_resources.hlsl, by stage: 0 hull shader, 1 domain shader. */
typedef struct _TESS_RESOURCES_OUTPUT
{
    float Data[2][TESS_RESOURCES_RESULTS][4];
    float Table[4], Edge, Inside; /* Of the patch-constant function. */
    float Position[4];
} TESS_RESOURCES_OUTPUT;

int TessResourcesCompile(TESS_RESOURCES_STAGE Stages[2], uint32_t *LdsBytesPerPatch, uint32_t *OffchipBytesPerPatch);
/* UserData holds the 16 user SGPRs of the stage, as the draw wrote them. */
int TessResourcesRun(const uint32_t *HsUserData, const uint32_t *DsUserData, const TESS_RESOURCES_MEMORY *Memory,
                     uint32_t MemoryCount, uint32_t RingOffset, TESS_RESOURCES_OUTPUT *Output);
