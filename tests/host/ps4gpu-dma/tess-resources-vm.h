/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Run compiled LS, HS and DS programs on the registers and tables of a WDDM draw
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

/* With Volumes, volumes_hs and volumes_ds, which have three results each. */
int TessResourcesCompile(int Volumes, TESS_RESOURCES_STAGE Stages[2], uint32_t *LdsBytesPerPatch,
                         uint32_t *OffchipBytesPerPatch);
/* UserData holds the 16 user SGPRs of the stage, as the draw wrote them. */
int TessResourcesRun(const uint32_t *HsUserData, const uint32_t *DsUserData, const TESS_RESOURCES_MEMORY *Memory,
                     uint32_t MemoryCount, uint32_t RingOffset, TESS_RESOURCES_OUTPUT *Output);

/* draw_vs of test_tess_pipeline.hlsl as LS for patches of 4 points. Its elements have two
 * floats: slot 0 per vertex, slot 1 per instance and slot 2 per two instances. */
enum { TESS_DRAW_POINTS = 4, TESS_DRAW_LANES = 64 };

/* What the hardware loads for one vertex, and the two registers that it leaves in LDS. */
typedef struct _TESS_DRAW_VERTEX
{
    uint32_t VertexId, InstanceId; /* v0 and v3 */
    float Outputs[2][4];
} TESS_DRAW_VERTEX;

int TessDrawCompile(TESS_RESOURCES_STAGE *Ls, uint32_t *LdsBytesPerPatch);
/* One thread group of at most TESS_DRAW_LANES vertices. */
int TessDrawRun(const uint32_t *LsUserData, const TESS_RESOURCES_MEMORY *Memory, uint32_t MemoryCount,
                TESS_DRAW_VERTEX *Vertices, uint32_t Count);
