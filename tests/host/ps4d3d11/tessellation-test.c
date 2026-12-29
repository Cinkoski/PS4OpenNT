/*
 * PROJECT:     PS4 OpenNT host tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Execute translated tessellation pipelines and compare the rings
 *              with a CPU model
 */

#include "dxbc_gcn.h"
#include "gcn2-semantic-vm.h"
#include "test_tess_pipeline_shex.h"
#include "test_tess_probe_shex.h"
#include "test_tessellation_shex.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* The probe headers of the miniport expect the WDK types. */
#define VOID void
#define TRUE 1
#define FALSE 0
#define MAXULONG UINT32_MAX
typedef char CHAR;
typedef unsigned char UCHAR, BOOLEAN;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG;
typedef int32_t LONG;

#include "ps4_gfx7_tess_plan.h"
#include "ps4_gfx7_tess_probe.h"
#include "ps4_gfx7_tess_gs_probe.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

enum
{
    MAX_POINTS = 32,
    MAX_REGISTERS = 10,
    MAX_PATCHES = 24,
    MAX_CONSTANTS = 10,
    MAX_WAVES = 2,
    WAVE_LANES = GCN2_SEM_MAX_LANES,
    GUARD = 0xcdcdcdcd
};

#define TABLE_BASE    UINT64_C(0x200000000)
#define VERTEX_BASE   UINT64_C(0x1000000)
#define CB0_BASE      UINT64_C(0x2000000)
#define CB1_BASE      UINT64_C(0x3000000)
#define VALUES_BASE   UINT64_C(0x4000000)
#define OFFCHIP_BASE  UINT64_C(0x5000000)
#define FACTOR_BASE   UINT64_C(0x6000000)
#define TEXTURE_BASE  UINT64_C(0x7000000)
#define ESGS_BASE     UINT64_C(0x8000000)
#define SO_BASE       UINT64_C(0x9000000)

/* cb0 of test_tess_pipeline.hlsl. */
typedef struct _CONSTANTS
{
    float Scale[4];
    uint32_t Index;
    uint32_t Count;
    float Limit;
    float Padding;
} CONSTANTS;

typedef struct _PATCH_INPUT
{
    float (*Points)[MAX_REGISTERS][4]; /* Vertex shader outputs: point, register, component. */
    uint32_t Primitive;
} PATCH_INPUT;

/* What the hull shader has to produce, as raw DWORDs. */
typedef struct _PATCH_OUTPUT
{
    float Points[MAX_POINTS][MAX_REGISTERS][4];
    uint32_t Constants[MAX_CONSTANTS][4]; /* By register, with the factors. */
    float Factors[6];                     /* In ring order. */
} PATCH_OUTPUT;

typedef struct _PIPELINE
{
    const char *Name;
    const uint32_t *Vs, *Hs, *Ds;
    uint32_t VsLength, HsLength, DsLength;
    uint32_t Registers; /* Vertex shader inputs and outputs. */
    uint32_t InputPoints, OutputPoints, Patches;
    void (*Model)(const PATCH_INPUT *Input, PATCH_OUTPUT *Output);
    /* Domain shader outputs by register. Components that it does not write keep the guard. */
    void (*DsModel)(const PATCH_OUTPUT *Patch, uint32_t Primitive, const float Location[3],
                    float Outputs[MAX_REGISTERS][4]);
} PIPELINE;

typedef struct _FIXTURE
{
    PS4_GCN_TESS_LAYOUT Layout;
    PS4_GCN_PROGRAM Ls, Hs, Ds;
    float Vertices[MAX_PATCHES * MAX_POINTS][MAX_REGISTERS][4];
    PATCH_OUTPUT Expected[MAX_PATCHES];
    uint32_t Offchip[8192], Factors[160];
    uint8_t Lds[GCN2_SEM_LDS_BYTES];
} FIXTURE;

static const CONSTANTS g_Constants = {{2.0f, 3.0f, 1.0f, 0.5f}, 1u, 3u, 20.0f, 0.0f};
static float g_MoreConstants[8][4], g_Values[8][4];
static const float g_Texel[4] = {5.0f, 6.0f, 7.0f, 8.0f}; /* Map has one texel. */

static uint32_t
float_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/* ---- CPU models of the hull shaders in test_tess_pipeline.hlsl ---- */

static void
copy_points(const PATCH_INPUT *input, PATCH_OUTPUT *output, uint32_t count)
{
    memcpy(output->Points, input->Points, count * sizeof(output->Points[0]));
}

/* The factor in component x of a patch-constant register. */
static void
set_factor(PATCH_OUTPUT *output, uint32_t ring_index, uint32_t reg, float value)
{
    output->Factors[ring_index] = value;
    output->Constants[reg][0] = float_bits(value);
}

static float
clamp(float value, float low, float high)
{
    value = value > low ? value : low;
    return value < high ? value : high;
}

static void
tri_points_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    uint32_t i, ch;

    for (i = 0u; i < 3u; ++i)
    {
        const uint32_t next = (i + 1u) % 4u;

        for (ch = 0u; ch < 4u; ++ch)
            output->Points[i][0][ch] = (ch < 3u ? input->Points[i][0][ch] : 1.0f) * g_Constants.Scale[ch] +
                                       input->Points[next][2][ch];
        for (ch = 0u; ch < 2u; ++ch)
            output->Points[i][1][ch] = input->Points[3u - i][1][ch];
        for (ch = 0u; ch < 3u; ++ch)
            output->Points[i][2][ch] = input->Points[next][0][ch] + g_MoreConstants[i + g_Constants.Index][ch] +
                                       (float)input->Primitive;
    }
}

static void
tri_constants_model(const PATCH_INPUT *input, PATCH_OUTPUT *output, const float edges[3], float inside)
{
    uint32_t i, ch;

    for (i = 0u; i < 3u; ++i)
        set_factor(output, i, i, edges[i]);
    set_factor(output, 3u, 3u, inside);
    for (i = 0u; i < 4u; ++i)
        for (ch = 0u; ch < 3u; ++ch)
            output->Constants[4u + i][ch] = float_bits(input->Points[i][0][ch] + output->Points[i % 3u][2][ch] +
                                                       (float)input->Primitive);
}

static void
tri_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    float edges[3];
    uint32_t i;

    tri_points_model(input, output);
    for (i = 0u; i < 3u; ++i)
        edges[i] = clamp(output->Points[i][0][0] - output->Points[(i + 1u) % 3u][0][1], 1.0f, g_Constants.Limit);
    tri_constants_model(input, output, edges, (edges[0] + edges[1] + edges[2]) * 0.5f);
}

/* The join phase takes the edges from the fork phase. */
static void
tri_join_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    float edges[3];
    uint32_t i, ch;

    tri_points_model(input, output);
    for (i = 0u; i < 3u; ++i)
    {
        float square = 0.0f;

        for (ch = 0u; ch < 3u; ++ch)
        {
            const float edge = output->Points[i][0][ch] - output->Points[(i + 1u) % 3u][0][ch];

            square += edge * edge;
        }
        edges[i] = clamp(sqrtf(square) * g_Constants.Scale[3], 1.0f, 64.0f);
    }
    tri_constants_model(input, output, edges, (edges[0] + edges[1] + edges[2]) * 0.25f);
}

static void
quad_constants_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    const int returned = input->Primitive == g_Constants.Count;
    float bias[4] = {1.0f, 2.0f, 3.0f, 4.0f}, edges[4];
    uint32_t i, ch;

    for (i = 0u; i < g_Constants.Count + input->Primitive; ++i)
        bias[i * g_Constants.Index % 4u] += (float)i;
    for (i = 0u; i < 4u; ++i)
    {
        edges[i] = output->Points[i][1u + g_Constants.Index][0] + bias[i];
        set_factor(output, i, i, clamp(edges[i], -1e30f, 16.0f)); /* FXC applies maxtessfactor. */
        for (ch = 0u; ch < 4u; ++ch)
            output->Constants[6u + i][ch] = returned ? 0u :
                float_bits(input->Points[i][0][ch] + output->Points[g_Constants.Index][0][3]);
    }
    set_factor(output, 4u, 4u, returned ? 0.0f : clamp(edges[3], -1e30f, 16.0f));
    set_factor(output, 5u, 5u, returned ? 0.0f : clamp(edges[1], -1e30f, 16.0f));
    output->Constants[0][1] = returned ? 3u : input->Primitive % 4u;
}

static void
quad_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    uint32_t i, r, ch;

    for (i = 0u; i < 4u; ++i)
    {
        int returned;

        for (ch = 0u; ch < 4u; ++ch)
            output->Points[i][0][ch] = input->Points[i][0][ch] * 2.0f + g_Values[i][ch];
        returned = output->Points[i][0][0] > g_Constants.Limit;
        for (r = 1u; r <= 4u; ++r)
            for (ch = 0u; ch < 4u; ++ch)
                output->Points[i][r][ch] = returned ? input->Points[0][r][ch] :
                    r == 2u ? input->Points[3u - i][1u + g_Constants.Index][ch] : input->Points[i][r][ch];
    }
    quad_constants_model(input, output);
}

static void
quad_pass_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    copy_points(input, output, 4u);
    quad_constants_model(input, output);
}

/* Isoline factors: the ring wants detail in front of density. */
static void
line_points_model(const PATCH_INPUT *input, PATCH_OUTPUT *output, uint32_t count)
{
    uint32_t i, ch;

    copy_points(input, output, count);
    set_factor(output, 1u, 0u, input->Points[1][1][0]);
    set_factor(output, 0u, 1u, input->Points[g_Constants.Index][0][3]);
    for (i = 0u; i < 2u; ++i)
        for (ch = 0u; ch < 4u; ++ch)
            output->Constants[2u + i][ch] = float_bits(input->Points[i][0][ch] + input->Points[count - 1u - i][0][ch]);
}

static void
line_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    line_points_model(input, output, 4u);
}

static void
line32_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    line_points_model(input, output, 32u);
}

static void
single_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    uint32_t ch;

    for (ch = 0u; ch < 4u; ++ch)
    {
        output->Points[0][0][ch] = input->Points[31][0][ch] + input->Points[g_Constants.Index][1][ch];
        output->Points[0][1][ch] = input->Points[0][0][ch];
    }
    set_factor(output, 1u, 0u, 3.0f);
    set_factor(output, 0u, 1u, g_Constants.Limit);
}

static void
wide_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    copy_points(input, output, 32u);
    set_factor(output, 1u, 0u, 3.0f);
    set_factor(output, 0u, 1u, g_Constants.Limit);
}

/* test_tessellation.hlsl: factors from an immediate constant buffer. */
static void
canonical_model(const PATCH_INPUT *input, PATCH_OUTPUT *output, uint32_t points, uint32_t edges, uint32_t inside)
{
    uint32_t i;

    copy_points(input, output, points);
    for (i = 0u; i < edges; ++i)
        set_factor(output, edges == 2u ? 1u - i : i, i, 2.0f + (float)i);
    for (i = 0u; i < inside; ++i)
        set_factor(output, edges + i, edges + i, 3.0f + (float)i);
    output->Constants[0][1] = float_bits(input->Points[0][0][3]);
}

static void
canonical_line_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    canonical_model(input, output, 2u, 2u, 0u);
}

static void
canonical_tri_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    canonical_model(input, output, 3u, 3u, 1u);
}

static void
canonical_quad_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    canonical_model(input, output, 4u, 4u, 2u);
}

/* ---- CPU models of the domain shaders ---- */

static float
constant(const PATCH_OUTPUT *patch, uint32_t reg, uint32_t component)
{
    float value;
    memcpy(&value, &patch->Constants[reg][component], sizeof(value));
    return value;
}

static void
tri_ds_model(const PATCH_OUTPUT *patch, uint32_t primitive, const float location[3], float outputs[MAX_REGISTERS][4])
{
    const uint32_t index = g_Constants.Index;
    uint32_t i, ch;

    for (ch = 0u; ch < 4u; ++ch)
    {
        float position = 0.0f;

        for (i = 0u; i < 3u; ++i)
            position += patch->Points[i][0][ch] * location[i];
        outputs[0][ch] = position * g_Constants.Scale[ch] + g_MoreConstants[index][ch] +
                         (ch < 3u ? constant(patch, 4u + (primitive + index) % 4u, ch) : 0.0f);
        if (!ch)
            outputs[3][0] = position; /* SV_ClipDistance */
    }
    for (ch = 0u; ch < 2u; ++ch)
        outputs[1][ch] = patch->Points[0][1][ch] * location[0] + patch->Points[1][1][ch] * location[1] +
                         patch->Points[2][1][ch] * location[2];
    for (ch = 0u; ch < 3u; ++ch)
        outputs[2][ch] = (patch->Points[index][2][ch] + constant(patch, 3u, 0u)) + constant(patch, 1u, 0u);
}

static void
quad_ds_model(const PATCH_OUTPUT *patch, uint32_t primitive, const float location[3], float outputs[MAX_REGISTERS][4])
{
    const uint32_t index = g_Constants.Index, selector = patch->Constants[0][1];
    uint32_t ch;

    (void)primitive;
    for (ch = 0u; ch < 4u; ++ch)
        outputs[0][ch] = patch->Points[index][0][ch] * location[0] +
                         (ch < 2u ? patch->Points[1][1u + index][ch] : ch == 2u ? location[1] : 1.0f) +
                         constant(patch, 6u + index, ch) + patch->Points[selector][0][ch] +
                         g_Constants.Scale[ch] * constant(patch, 5u, 0u);
}

static void
quad_map_ds_model(const PATCH_OUTPUT *patch, uint32_t primitive, const float location[3],
                  float outputs[MAX_REGISTERS][4])
{
    uint32_t ch;

    (void)primitive;
    (void)location;
    for (ch = 0u; ch < 4u; ++ch)
        outputs[0][ch] = patch->Points[0][0][ch] + g_Texel[ch] + g_Values[g_Constants.Index][ch];
}

static void
line_points_ds_model(const PATCH_OUTPUT *patch, const float location[3], float outputs[MAX_REGISTERS][4],
                     uint32_t count)
{
    uint32_t ch;

    for (ch = 0u; ch < 4u; ++ch)
        outputs[0][ch] = patch->Points[0][0][ch] * location[0] + patch->Points[count - 1u][1][ch] * location[1] +
                         constant(patch, 3u, ch);
}

static void
line_ds_model(const PATCH_OUTPUT *patch, uint32_t primitive, const float location[3], float outputs[MAX_REGISTERS][4])
{
    (void)primitive;
    line_points_ds_model(patch, location, outputs, 4u);
}

static void
line32_ds_model(const PATCH_OUTPUT *patch, uint32_t primitive, const float location[3], float outputs[MAX_REGISTERS][4])
{
    (void)primitive;
    line_points_ds_model(patch, location, outputs, 32u);
}

static void
single_ds_model(const PATCH_OUTPUT *patch, uint32_t primitive, const float location[3], float outputs[MAX_REGISTERS][4])
{
    uint32_t ch;

    (void)primitive;
    for (ch = 0u; ch < 4u; ++ch)
        outputs[0][ch] = patch->Points[0][0][ch] + patch->Points[0][1][ch] * location[0] + location[1];
}

static void
wide_ds_model(const PATCH_OUTPUT *patch, uint32_t primitive, const float location[3], float outputs[MAX_REGISTERS][4])
{
    uint32_t ch;

    (void)primitive;
    for (ch = 0u; ch < 4u; ++ch)
        outputs[0][ch] = patch->Points[31][8][ch] + patch->Points[31][g_Constants.Index][ch] * location[0] +
                         patch->Points[g_Constants.Index][8][ch] * location[1];
}

static void
canonical_line_ds_model(const PATCH_OUTPUT *patch, uint32_t primitive, const float location[3],
                        float outputs[MAX_REGISTERS][4])
{
    (void)primitive;
    outputs[0][0] = location[0];
    outputs[0][1] = location[1];
    outputs[0][2] = constant(patch, 0u, 1u);
    outputs[0][3] = 1.0f;
}

static void
canonical_ds_model(const PATCH_OUTPUT *patch, uint32_t primitive, const float location[3],
                   float outputs[MAX_REGISTERS][4])
{
    uint32_t ch;

    (void)primitive;
    for (ch = 0u; ch < 4u; ++ch)
        outputs[0][ch] = patch->Points[0][0][ch] +
                         (ch < 2u ? location[ch] : ch == 2u ? constant(patch, 0u, 1u) : 0.0f);
}

#define SHADER(name) name##_shex
#define LENGTH(name) ARRAY_SIZE(name##_shex)
#define PIPELINE_ENTRY(name, vs, hs, ds, registers, inputs, outputs, patches, model, ds_model) \
    {name, SHADER(vs), SHADER(hs), SHADER(ds), LENGTH(vs), LENGTH(hs), LENGTH(ds), \
     registers, inputs, outputs, patches, model, ds_model}

static const PIPELINE g_Pipelines[] = {
    /* Patch 21 is in both waves, so its patch constants need the barrier. */
    PIPELINE_ENTRY("tri 4 -> 3", pipe_tri_vs, pipe_tri_hs, pipe_tri_ds, 3u, 4u, 3u, 24u, tri_model, tri_ds_model),
    PIPELINE_ENTRY("tri with a join phase", pipe_tri_vs, pipe_tri_join_hs, pipe_tri_ds, 3u, 4u, 3u, 7u,
                   tri_join_model, tri_ds_model),
    PIPELINE_ENTRY("quad 4 -> 4", pipe_quad_vs, pipe_quad_hs, pipe_quad_ds, 5u, 4u, 4u, 5u, quad_model, quad_ds_model),
    PIPELINE_ENTRY("quad copy in tokens", pipe_quad_vs, pipe_quad_pass_hs, pipe_quad_ds, 5u, 4u, 4u, 3u,
                   quad_pass_model, quad_ds_model),
    PIPELINE_ENTRY("quad with a displacement map", pipe_quad_vs, pipe_quad_hs, pipe_quad_map_ds, 5u, 4u, 4u, 5u,
                   quad_model, quad_map_ds_model),
    PIPELINE_ENTRY("isoline 4 -> 4", pipe_line_vs, pipe_line_hs, pipe_line_ds, 2u, 4u, 4u, 8u, line_model, line_ds_model),
    PIPELINE_ENTRY("isoline 32 -> 32", pipe_line_vs, pipe_line32_hs, pipe_line32_ds, 2u, 32u, 32u, 2u, line32_model,
                   line32_ds_model),
    PIPELINE_ENTRY("isoline 32 -> 1", pipe_line_vs, pipe_single_hs, pipe_single_ds, 2u, 32u, 1u, 4u, single_model, single_ds_model),
    PIPELINE_ENTRY("large patch", pipe_wide_vs, pipe_wide_hs, pipe_wide_ds, 9u, 32u, 32u, 2u, wide_model, wide_ds_model),
    PIPELINE_ENTRY("canonical isoline", pipe_line_vs, isoline_hs, isoline_ds, 2u, 2u, 2u, 3u, canonical_line_model,
                   canonical_line_ds_model),
    PIPELINE_ENTRY("canonical tri", pipe_line_vs, tri_hs, tri_ds, 2u, 3u, 3u, 3u, canonical_tri_model, canonical_ds_model),
    PIPELINE_ENTRY("canonical quad", pipe_line_vs, quad_hs, quad_ds, 2u, 4u, 4u, 3u, canonical_quad_model, canonical_ds_model),
};

/* ---- Execution ---- */

static void
buffer_descriptor(uint32_t descriptor[4], uint64_t base, uint32_t stride, uint32_t bytes)
{
    descriptor[0] = (uint32_t)base;
    descriptor[1] = (uint32_t)(base >> 32) | (stride << 16);
    descriptor[2] = stride ? bytes / stride : bytes;
    descriptor[3] = 0u;
}

static void
fill_table(const PS4_GCN_PROGRAM *program, uint32_t table[0x800 / 4])
{
    uint32_t i;

    memset(table, 0, 0x800);
    buffer_descriptor(table + 4u, CB1_BASE, 0u, sizeof(g_MoreConstants));
    for (i = 0u; i < 8u; ++i)
        if (program->SrvSlots[i] == 1u)
            buffer_descriptor(table + 0x10u + i * 8u, VALUES_BASE, 16u, sizeof(g_Values));
}

/* The table of a hardware VS. */
static void
fill_ds_table(const PS4_GCN_PROGRAM *program, uint32_t table[0x800 / 4])
{
    uint32_t i;

    memset(table, 0, 0x800);
    buffer_descriptor(table + 4u, CB1_BASE, 0u, sizeof(g_MoreConstants));
    for (i = 0u; i < 16u; ++i)
    {
        uint32_t *descriptor = table + (i < 8u ? 0x340u + i * 32u : 0x660u + (i - 8u) * 32u) / 4u;

        if (program->SrvSlots[i] == 1u)
            buffer_descriptor(descriptor, VALUES_BASE, 16u, sizeof(g_Values));
        if (program->SrvSlots[i] == 3u)
        {
            descriptor[0] = (uint32_t)(TEXTURE_BASE >> 8);
            descriptor[1] = (0x0eu << 20) | (7u << 26); /* 32_32_32_32_FLOAT, 1 x 1 */
            descriptor[3] = 4u | (5u << 3) | (6u << 6) | (7u << 9) | (8u << 28);
        }
        if (program->SamplerSlots[i] == 2u)
            table[0x150u / 4u + i * 4u] = 2u | (2u << 3) | (2u << 6); /* Clamp, point */
    }
}

static int
map_common(GCN2_SEM_VM *vm, uint32_t *table, uint32_t table_bytes)
{
    const uint32_t address[2] = {(uint32_t)TABLE_BASE, (uint32_t)(TABLE_BASE >> 32)};
    uint32_t cb0[4];

    buffer_descriptor(cb0, CB0_BASE, 0u, sizeof(g_Constants));
    Gcn2SemSetSgprs(vm, 0u, address, 2u);
    Gcn2SemSetSgprs(vm, 2u, cb0, 4u);
    return Gcn2SemMapMemory(vm, TABLE_BASE, table, table_bytes, 0) ||
           Gcn2SemMapMemory(vm, CB0_BASE, (void *)&g_Constants, sizeof(g_Constants), 0) ||
           Gcn2SemMapMemory(vm, CB1_BASE, g_MoreConstants, sizeof(g_MoreConstants), 0) ||
           Gcn2SemMapMemory(vm, VALUES_BASE, g_Values, sizeof(g_Values), 0);
}

static uint64_t
wave_mask(uint32_t lanes)
{
    return lanes >= WAVE_LANES ? UINT64_MAX : (UINT64_C(1) << lanes) - 1u;
}

static int
run_ls(const PIPELINE *pipeline, FIXTURE *fixture)
{
    const uint32_t count = pipeline->Patches * pipeline->InputPoints;
    static GCN2_SEM_VM vm;
    static uint32_t table[0x1a00 / 4];
    uint32_t first, lane, descriptor[4];

    memset(fixture->Lds, 0xcd, sizeof(fixture->Lds));
    buffer_descriptor(descriptor, VERTEX_BASE, 0u, sizeof(fixture->Vertices));
    for (first = 0u; first < count; first += WAVE_LANES)
    {
        Gcn2SemInit(&vm, fixture->Ls.Code, fixture->Ls.CodeDwords, wave_mask(count - first));
        memcpy(vm.Lds, fixture->Lds, sizeof(vm.Lds));
        if (map_common(&vm, table, sizeof(table)) ||
            Gcn2SemMapMemory(&vm, VERTEX_BASE, fixture->Vertices, sizeof(fixture->Vertices), 0))
            return -1;
        Gcn2SemSetSgprs(&vm, 6u, descriptor, 4u);
        vm.Sgprs[10] = 0u;
        vm.Sgprs[11] = 0u;
        vm.Sgprs[12] = sizeof(fixture->Vertices[0]);
        for (lane = 0u; lane < WAVE_LANES; ++lane)
        {
            Gcn2SemSetLaneVgpr(&vm, 0u, lane, first + lane);
            Gcn2SemSetLaneVgpr(&vm, 1u, lane, first + lane);
        }
        if (Gcn2SemRun(&vm))
        {
            fprintf(stderr, "FAIL [%s]: LS %s\n", pipeline->Name, Gcn2SemError(&vm));
            return -1;
        }
        memcpy(fixture->Lds, vm.Lds, sizeof(vm.Lds));
    }
    return 0;
}

enum { OFFCHIP_GROUP_OFFSET = 256, FACTOR_GROUP_OFFSET = 32, FIRST_PRIMITIVE = 1 };

static int
init_hs_wave(const PIPELINE *pipeline, FIXTURE *fixture, GCN2_SEM_VM *vm, uint32_t *table, uint32_t table_bytes,
             uint32_t first)
{
    const uint32_t lanes = pipeline->Patches * pipeline->OutputPoints - first;
    uint32_t lane, descriptor[4];

    Gcn2SemInit(vm, fixture->Hs.Code, fixture->Hs.CodeDwords, wave_mask(lanes));
    vm->StopAtBarrier = 1;
    if (map_common(vm, table, table_bytes) ||
        Gcn2SemMapMemory(vm, OFFCHIP_BASE, fixture->Offchip, sizeof(fixture->Offchip), 1) ||
        Gcn2SemMapMemory(vm, FACTOR_BASE, fixture->Factors, sizeof(fixture->Factors), 1))
        return -1;
    buffer_descriptor(descriptor, OFFCHIP_BASE, 0u, sizeof(fixture->Offchip));
    Gcn2SemSetSgprs(vm, 6u, descriptor, 4u);
    buffer_descriptor(descriptor, FACTOR_BASE, 0u, sizeof(fixture->Factors));
    Gcn2SemSetSgprs(vm, 10u, descriptor, 4u);
    vm->Sgprs[14] = pipeline->Patches;
    vm->Sgprs[15] = 0xdeadu;
    vm->Sgprs[16] = OFFCHIP_GROUP_OFFSET;
    vm->Sgprs[17] = FACTOR_GROUP_OFFSET;
    for (lane = 0u; lane < lanes && lane < WAVE_LANES; ++lane)
    {
        const uint32_t patch = (first + lane) / pipeline->OutputPoints;
        const uint32_t point = (first + lane) % pipeline->OutputPoints;

        Gcn2SemSetLaneVgpr(vm, 0u, lane, FIRST_PRIMITIVE + patch);
        /* The fields next to the IDs are not defined to be zero. */
        Gcn2SemSetLaneVgpr(vm, 1u, lane, patch | (point << 8) | 0xffffe000u);
    }
    return 0;
}

/* The waves of the thread group share LDS and meet at every barrier. */
static int
run_hs(const PIPELINE *pipeline, FIXTURE *fixture)
{
    static GCN2_SEM_VM vm[MAX_WAVES];
    static uint32_t table[0x800 / 4];
    const uint32_t waves = (pipeline->Patches * pipeline->OutputPoints + WAVE_LANES - 1u) / WAVE_LANES;
    uint32_t wave;

    if (waves > MAX_WAVES)
        return -1;
    fill_table(&fixture->Hs, table);
    memset(fixture->Offchip, 0xcd, sizeof(fixture->Offchip));
    memset(fixture->Factors, 0xcd, sizeof(fixture->Factors));
    for (wave = 0u; wave < waves; ++wave)
        if (init_hs_wave(pipeline, fixture, &vm[wave], table, sizeof(table), wave * WAVE_LANES))
            return -1;
    while (!vm[0].Ended)
        for (wave = 0u; wave < waves; ++wave)
        {
            memcpy(vm[wave].Lds, fixture->Lds, sizeof(fixture->Lds));
            if (Gcn2SemRun(&vm[wave]))
            {
                fprintf(stderr, "FAIL [%s]: HS %s\n", pipeline->Name, Gcn2SemError(&vm[wave]));
                return -1;
            }
            memcpy(fixture->Lds, vm[wave].Lds, sizeof(fixture->Lds));
        }
    for (wave = 1u; wave < waves; ++wave)
        if (!vm[wave].Ended)
            return -1;
    return 0;
}

/* Lane i evaluates one domain point of patch i % Patches. */
static uint32_t
ds_location(const PIPELINE *pipeline, uint32_t lane, float location[3])
{
    location[0] = (float)(lane % 5u) * 0.125f;
    location[1] = (float)(lane % 3u) * 0.25f;
    location[2] = 1.0f - (location[0] + location[1]);
    return lane % pipeline->Patches;
}

/* Everything but the system SGPRs, which depend on the hardware stage. */
static int
start_ds(const PIPELINE *pipeline, FIXTURE *fixture, uint32_t table[0x800 / 4], GCN2_SEM_VM *vm)
{
    const int primitive_id = ((fixture->Ds.PgmRsrc1 >> 24) & 3u) == 3u;
    uint32_t lane, descriptor[4];

    Gcn2SemInit(vm, fixture->Ds.Code, fixture->Ds.CodeDwords, UINT64_MAX);
    if (map_common(vm, table, 0x800) ||
        Gcn2SemMapMemory(vm, TEXTURE_BASE, (void *)g_Texel, sizeof(g_Texel), 0) ||
        Gcn2SemMapMemory(vm, OFFCHIP_BASE, fixture->Offchip, sizeof(fixture->Offchip), 0))
        return -1;
    buffer_descriptor(descriptor, OFFCHIP_BASE, 0u, sizeof(fixture->Offchip));
    Gcn2SemSetSgprs(vm, 6u, descriptor, 4u);
    vm->Sgprs[10] = pipeline->Patches;
    for (lane = 11u; lane < 24u; ++lane)
        vm->Sgprs[lane] = 0xdeadu;
    for (lane = 0u; lane < WAVE_LANES; ++lane)
    {
        float location[3];
        const uint32_t patch = ds_location(pipeline, lane, location);

        Gcn2SemSetLaneVgpr(vm, 0u, lane, float_bits(location[0]));
        Gcn2SemSetLaneVgpr(vm, 1u, lane, float_bits(location[1]));
        Gcn2SemSetLaneVgpr(vm, 2u, lane, patch);
        /* The hardware loads v3 only when VGPR_COMP_CNT is 3. */
        Gcn2SemSetLaneVgpr(vm, 3u, lane, primitive_id ? FIRST_PRIMITIVE + patch : 0xdeadu);
    }
    return 0;
}

static int
finish_ds(const PIPELINE *pipeline, GCN2_SEM_VM *vm)
{
    if (Gcn2SemRun(vm))
    {
        fprintf(stderr, "FAIL [%s]: DS %s\n", pipeline->Name, Gcn2SemError(vm));
        return -1;
    }
    return 0;
}

static int
run_ds(const PIPELINE *pipeline, FIXTURE *fixture, GCN2_SEM_VM *vm)
{
    static uint32_t table[0x800 / 4];

    fill_ds_table(&fixture->Ds, table);
    if (start_ds(pipeline, fixture, table, vm))
        return -1;
    /* s16 is the stream-output slot of a hardware VS; the off-chip offset follows it. */
    vm->Sgprs[17] = OFFCHIP_GROUP_OFFSET;
    return finish_ds(pipeline, vm);
}

static int
check_ds(const PIPELINE *pipeline, const FIXTURE *fixture, const GCN2_SEM_VM *vm)
{
    uint32_t lane, r, ch, slot;

    for (lane = 0u; lane < WAVE_LANES; ++lane)
    {
        float location[3], outputs[MAX_REGISTERS][4];
        const uint32_t patch = ds_location(pipeline, lane, location);

        memset(outputs, 0xcd, sizeof(outputs));
        pipeline->DsModel(&fixture->Expected[patch], FIRST_PRIMITIVE + patch, location, outputs);
        for (r = 0u; r < MAX_REGISTERS; ++r)
        {
            const uint32_t clip = r == 3u;
            uint32_t target = r ? UINT32_MAX : 12u;

            for (slot = 0u; slot < fixture->Ds.ParamCount && r; ++slot)
                if (fixture->Ds.ParamRegMap[slot] == r)
                    target = 32u + slot;
            for (ch = 0u; ch < 4u; ++ch)
            {
                const uint32_t expected = float_bits(outputs[r][ch]);

                if (expected == (uint32_t)GUARD)
                    continue;
                if (target == UINT32_MAX || vm->Exports[target][lane][ch] != expected ||
                    (clip && vm->Exports[13][lane][ch] != expected))
                {
                    fprintf(stderr, "FAIL [%s]: DS lane %u o%u.%c = 0x%08x, expected 0x%08x\n", pipeline->Name, lane,
                            r, "xyzw"[ch], target == UINT32_MAX ? 0u : vm->Exports[target][lane][ch], expected);
                    return -1;
                }
            }
        }
    }
    return 0;
}

/* What the domain shader writes in one lane, and the components that it writes at all. */
static void
ds_outputs(const PIPELINE *pipeline, const FIXTURE *fixture, uint32_t lane, float outputs[MAX_REGISTERS][4],
           uint8_t masks[MAX_REGISTERS])
{
    float location[3];
    const uint32_t patch = ds_location(pipeline, lane, location);
    uint32_t r, ch;

    memset(outputs, 0xcd, MAX_REGISTERS * sizeof(outputs[0]));
    memset(masks, 0, MAX_REGISTERS);
    pipeline->DsModel(&fixture->Expected[patch], FIRST_PRIMITIVE + patch, location, outputs);
    for (r = 0u; r < MAX_REGISTERS; ++r)
        for (ch = 0u; ch < 4u; ++ch)
            if (float_bits(outputs[r][ch]) != (uint32_t)GUARD)
                masks[r] |= 1u << ch;
}

/* The domain shader as ES: every output component goes to the ring that the GS reads. */
static int
check_ds_as_es(const PIPELINE *pipeline, FIXTURE *fixture)
{
    enum { RingDescriptor = 0xa0, RingOffset = 0x400, RingDwords = RingOffset / 4 + 16 * WAVE_LANES };
    static uint32_t table[0x800 / 4], ring[RingDwords];
    static GCN2_SEM_VM vm;
    PS4_GCN_POINT_GS_LAYOUT layout = {0};
    float outputs[MAX_REGISTERS][4];
    uint8_t masks[MAX_REGISTERS];
    uint32_t lane, r, ch, item, i;

    ds_outputs(pipeline, fixture, 0u, outputs, masks);
    memcpy(layout.InputMask, masks, sizeof(masks));
    for (r = 0u; r < MAX_REGISTERS; ++r)
        for (ch = 0u; ch < 4u; ++ch)
            layout.EsItemDwords += (masks[r] >> ch) & 1u;
    layout.GsVertexDwords = layout.MaxVertices = layout.Instances = 1u;
    layout.InputVertices = 3u;

    Ps4GcnFreeProgram(&fixture->Ds);
    if (Ps4GcnCompileDxbcDsEs(pipeline->Ds, pipeline->DsLength, 0u, &fixture->Layout, &layout, RingDescriptor,
                              &fixture->Ds) ||
        /* 16 user SGPRs and OC_LDS_EN; the bits above are EXCP_EN and LDS_SIZE of an ES. */
        fixture->Ds.PgmRsrc2 != 0xa0u || fixture->Ds.Stage != PS4_GCN_STAGE_ES || fixture->Ds.ParamCount)
    {
        fprintf(stderr, "FAIL [%s]: DS as ES: %s\n", pipeline->Name, fixture->Ds.ErrorMsg);
        return -1;
    }
    fill_ds_table(&fixture->Ds, table);
    buffer_descriptor(table + RingDescriptor / 4u, ESGS_BASE, 0u, sizeof(ring));
    /* 4-byte elements, 64-lane swizzle and ADD_TID, as Ps4Gfx7BuildGeometryGsRings. */
    table[RingDescriptor / 4u + 1u] |= 1u << 31;
    table[RingDescriptor / 4u + 3u] |= (1u << 19) | (3u << 21) | (1u << 23);
    memset(ring, 0xcd, sizeof(ring));
    if (start_ds(pipeline, fixture, table, &vm) || Gcn2SemMapMemory(&vm, ESGS_BASE, ring, sizeof(ring), 1))
        return -1;
    vm.Sgprs[16] = OFFCHIP_GROUP_OFFSET;
    vm.Sgprs[18] = RingOffset;
    if (finish_ds(pipeline, &vm))
        return -1;
    for (i = 0u; i < RingOffset / 4u; ++i)
        if (ring[i] != (uint32_t)GUARD)
            return -1;
    for (lane = 0u; lane < WAVE_LANES; ++lane)
    {
        ds_outputs(pipeline, fixture, lane, outputs, masks);
        for (r = item = 0u; r < MAX_REGISTERS; ++r)
            for (ch = 0u; ch < 4u; ++ch)
                if ((masks[r] >> ch) & 1u)
                {
                    const uint32_t actual = ring[RingOffset / 4u + item++ * WAVE_LANES + lane];

                    if (actual != float_bits(outputs[r][ch]))
                    {
                        fprintf(stderr, "FAIL [%s]: DS as ES lane %u o%u.%c = 0x%08x, expected 0x%08x\n",
                                pipeline->Name, lane, r, "xyzw"[ch], actual, float_bits(outputs[r][ch]));
                        return -1;
                    }
                }
    }
    return 0;
}

/* The domain shader as VS with register r in buffer r, behind r DWORDs of gap. */
static int
check_ds_stream_output(const PIPELINE *pipeline, FIXTURE *fixture)
{
    enum { Buffers = PS4_GCN_SO_SLOTS, BufferDwords = 512, WriteIndex = 5, Written = 41 };
    static uint32_t table[0x800 / 4], data[Buffers][BufferDwords], expected[Buffers][BufferDwords];
    static GCN2_SEM_VM vm;
    PS4_GCN_SO_ENTRY entries[2 * Buffers] = {{0}};
    uint32_t strides[Buffers] = {0}, starts[Buffers], count = 0u, buffer, lane, ch, dword;
    float outputs[MAX_REGISTERS][4];
    uint8_t masks[MAX_REGISTERS];

    ds_outputs(pipeline, fixture, 0u, outputs, masks);
    for (buffer = 0u; buffer < Buffers; ++buffer)
    {
        if (!masks[buffer])
            continue;
        if (buffer)
        {
            entries[count].OutputSlot = buffer;
            entries[count].Register = PS4_GCN_SO_GAP_REGISTER;
            entries[count++].RegisterMask = (1u << buffer) - 1u;
            strides[buffer] = buffer * 4u;
        }
        entries[count].OutputSlot = buffer;
        entries[count].Register = buffer;
        entries[count++].RegisterMask = masks[buffer];
        for (ch = 0u; ch < 4u; ++ch)
            strides[buffer] += ((masks[buffer] >> ch) & 1u) * 4u;
    }
    Ps4GcnFreeProgram(&fixture->Ds);
    if (Ps4GcnCompileDxbcDsSo(pipeline->Ds, pipeline->DsLength, NULL, 0u, 0u, 0u, entries, count, strides,
                              &fixture->Layout, &fixture->Ds) ||
        fixture->Ds.PgmRsrc2 != 0x1fa0u || fixture->Ds.Stage != PS4_GCN_STAGE_VS)
    {
        fprintf(stderr, "FAIL [%s]: DS stream output: %s\n", pipeline->Name, fixture->Ds.ErrorMsg);
        return -1;
    }
    fill_ds_table(&fixture->Ds, table);
    memset(data, 0xcd, sizeof(data));
    memset(expected, 0xcd, sizeof(expected));
    for (buffer = 0u; buffer < Buffers; ++buffer)
    {
        starts[buffer] = 3u + buffer * 7u;
        buffer_descriptor(table + PS4_GCN_VS_SO_SLOTS_DESC_OFFSET / 4u + buffer * 4u,
                          SO_BASE + buffer * sizeof(data[0]), 0u, sizeof(data[0]));
    }
    if (start_ds(pipeline, fixture, table, &vm) || Gcn2SemMapMemory(&vm, SO_BASE, data, sizeof(data), 1))
        return -1;
    vm.Sgprs[16] = Written << 16;
    vm.Sgprs[17] = WriteIndex;
    Gcn2SemSetSgprs(&vm, 18u, starts, Buffers);
    vm.Sgprs[22] = OFFCHIP_GROUP_OFFSET;
    if (finish_ds(pipeline, &vm))
        return -1;
    for (lane = 0u; lane < Written; ++lane)
    {
        ds_outputs(pipeline, fixture, lane, outputs, masks);
        for (buffer = 0u; buffer < Buffers; ++buffer)
            for (ch = 0u, dword = starts[buffer] + (WriteIndex + lane) * strides[buffer] / 4u + buffer; ch < 4u; ++ch)
                if ((masks[buffer] >> ch) & 1u)
                    expected[buffer][dword++] = float_bits(outputs[buffer][ch]);
    }
    for (buffer = 0u; buffer < Buffers; ++buffer)
        for (dword = 0u; dword < BufferDwords; ++dword)
            if (data[buffer][dword] != expected[buffer][dword])
            {
                fprintf(stderr, "FAIL [%s]: DS stream output buffer %u DWORD %u = 0x%08x, expected 0x%08x\n",
                        pipeline->Name, buffer, dword, data[buffer][dword], expected[buffer][dword]);
                return -1;
            }
    return check_ds(pipeline, fixture, &vm);
}

static int
compare_ring(const char *pipeline, const char *ring, const uint32_t *actual, const uint32_t *expected, uint32_t dwords)
{
    uint32_t i;

    for (i = 0u; i < dwords; ++i)
        if (actual[i] != expected[i])
        {
            fprintf(stderr, "FAIL [%s]: %s ring DWORD %u = 0x%08x, expected 0x%08x\n",
                    pipeline, ring, i, actual[i], expected[i]);
            return -1;
        }
    return 0;
}

/* Every DWORD that the layout does not name has to keep the guard value. */
static int
check_rings(const PIPELINE *pipeline, const FIXTURE *fixture)
{
    static uint32_t expected[ARRAY_SIZE(fixture->Offchip)];
    static uint32_t factors[ARRAY_SIZE(fixture->Factors)];
    const PS4_GCN_TESS_LAYOUT *layout = &fixture->Layout;
    uint32_t patch, point, r, ch;

    memset(expected, 0xcd, sizeof(expected));
    memset(factors, 0xcd, sizeof(factors));
    for (patch = 0u; patch < pipeline->Patches; ++patch)
    {
        const PATCH_OUTPUT *output = &fixture->Expected[patch];

        for (point = 0u; point < pipeline->OutputPoints; ++point)
            for (r = 0u; r < MAX_REGISTERS; ++r)
                for (ch = 0u; ch < 4u; ++ch)
                    if (layout->PointMask[r] & (1u << ch))
                        expected[(OFFCHIP_GROUP_OFFSET +
                                  (patch * pipeline->OutputPoints + point) * layout->PointBytes +
                                  layout->PointSlot[r] * 16u) / 4u + ch] = float_bits(output->Points[point][r][ch]);
        for (r = 0u; r < MAX_CONSTANTS; ++r)
            for (ch = 0u; ch < 4u; ++ch)
                if (layout->PatchMask[r] & (1u << ch))
                    expected[(OFFCHIP_GROUP_OFFSET + pipeline->Patches * pipeline->OutputPoints * layout->PointBytes +
                              patch * layout->PatchBytes + layout->PatchSlot[r] * 16u) / 4u + ch] =
                        output->Constants[r][ch];
        for (r = 0u; r < layout->FactorDwords; ++r)
            factors[FACTOR_GROUP_OFFSET / 4u + 1u + patch * layout->FactorDwords + r] =
                float_bits(output->Factors[r]);
    }
    factors[FACTOR_GROUP_OFFSET / 4u] = 0x80000000u;
    return compare_ring(pipeline->Name, "off-chip", fixture->Offchip, expected, ARRAY_SIZE(expected)) ||
           compare_ring(pipeline->Name, "factor", fixture->Factors, factors, ARRAY_SIZE(factors));
}

/* Link the domain shader to a pixel shader that reads SV_PrimitiveID, which is the
 * patch primitive ID. Every attribute has to find its parameter export. */
static int
check_pixel_shader(const PIPELINE *pipeline, FIXTURE *fixture)
{
    static GCN2_SEM_VM ds_vm, ps_vm;
    PS4_GCN_PROGRAM ps = {0};
    uint32_t attribute, slot, lane, ch;
    int result = -1;

    Ps4GcnFreeProgram(&fixture->Ds);
    if (Ps4GcnCompileDxbcDs(pipeline->Ds, pipeline->DsLength, NULL, 0u, PS4_GCN_COMPILE_VS_PRIMITIVE_ID, 0u,
                            &fixture->Layout, &fixture->Ds) ||
        Ps4GcnCompileDxbc(pipe_tri_ps_shex, ARRAY_SIZE(pipe_tri_ps_shex), NULL, 0u, NULL, 0u, NULL, 0u, 0u, &ps) ||
        ((fixture->Ds.PgmRsrc1 >> 24) & 3u) != 3u || run_ds(pipeline, fixture, &ds_vm) ||
        check_ds(pipeline, fixture, &ds_vm))
        goto done;
    Gcn2SemInit(&ps_vm, ps.Code, ps.CodeDwords, UINT64_MAX);
    for (attribute = 0u; attribute < ps.ParamCount; ++attribute)
    {
        for (slot = 0u; slot < fixture->Ds.ParamCount; ++slot)
            if (fixture->Ds.ParamRegMap[slot] == ps.ParamRegMap[attribute])
                break;
        if (slot == fixture->Ds.ParamCount)
            goto done;
        for (lane = 0u; lane < WAVE_LANES * 12u; ++lane)
            Gcn2SemSetInterpPlane(&ps_vm, attribute, lane % 4u, lane / 4u % 3u, lane / 12u,
                                  ds_vm.Exports[32u + slot][lane / 12u][lane % 4u]);
    }
    if (Gcn2SemRun(&ps_vm))
    {
        fprintf(stderr, "FAIL [%s]: PS %s\n", pipeline->Name, Gcn2SemError(&ps_vm));
        goto done;
    }
    for (lane = 0u; lane < WAVE_LANES; ++lane)
    {
        float location[3], outputs[MAX_REGISTERS][4], expected[4];
        const uint32_t patch = ds_location(pipeline, lane, location);

        pipeline->DsModel(&fixture->Expected[patch], FIRST_PRIMITIVE + patch, location, outputs);
        expected[0] = outputs[1][0];
        expected[1] = outputs[1][1];
        expected[2] = outputs[2][0] + outputs[2][2];
        expected[3] = (float)(FIRST_PRIMITIVE + patch);
        for (ch = 0u; ch < 4u; ++ch)
            if (ps_vm.Exports[0][lane][ch] != float_bits(expected[ch]))
                goto done;
    }
    result = 0;
done:
    if (result)
        fprintf(stderr, "FAIL [%s]: pixel shader behind the domain shader %s%s\n", pipeline->Name,
                fixture->Ds.ErrorMsg, ps.ErrorMsg);
    Ps4GcnFreeProgram(&ps);
    return result;
}

static int
test_pipeline(const PIPELINE *pipeline)
{
    static FIXTURE fixture;
    static GCN2_SEM_VM vm;
    PS4_GCN_ADVANCED_STAGE_INFO hs, ds;
    PS4_GCN_INPUT_ELEMENT elements[MAX_REGISTERS];
    uint32_t i, r, ch;
    int result = -1;

    memset(&fixture, 0, sizeof(fixture));
    memset(elements, 0, sizeof(elements));
    for (r = 0u; r < pipeline->Registers; ++r)
    {
        elements[r].InputRegister = r;
        elements[r].AlignedByteOffset = r * 16u;
        elements[r].DxgiFormat = 2u; /* R32G32B32A32_FLOAT */
    }
    for (i = 0u; i < MAX_PATCHES * MAX_POINTS; ++i)
        for (r = 0u; r < MAX_REGISTERS; ++r)
            for (ch = 0u; ch < 4u; ++ch)
                fixture.Vertices[i][r][ch] = (float)((i * 7u + r * 11u + ch * 5u) % 31u);

    if (Ps4GcnReadAdvancedStageInfo(pipeline->Hs, pipeline->HsLength, &hs) ||
        Ps4GcnReadAdvancedStageInfo(pipeline->Ds, pipeline->DsLength, &ds) ||
        Ps4GcnPlanTessLayout(&hs, &ds, &fixture.Layout) ||
        fixture.Layout.InputControlPoints != pipeline->InputPoints ||
        fixture.Layout.OutputControlPoints != pipeline->OutputPoints)
    {
        fprintf(stderr, "FAIL [%s]: layout\n", pipeline->Name);
        return -1;
    }
    if (Ps4GcnCompileDxbcLs(pipeline->Vs, pipeline->VsLength, elements, pipeline->Registers,
                            &fixture.Layout.Ls, &fixture.Ls) ||
        Ps4GcnCompileDxbcHs(pipeline->Hs, pipeline->HsLength, &fixture.Layout, &fixture.Hs) ||
        Ps4GcnCompileDxbcDs(pipeline->Ds, pipeline->DsLength, NULL, 0u, 0u, 0u, &fixture.Layout, &fixture.Ds))
    {
        fprintf(stderr, "FAIL [%s]: compile: %s%s%s\n", pipeline->Name, fixture.Ls.ErrorMsg, fixture.Hs.ErrorMsg,
                fixture.Ds.ErrorMsg);
        goto done;
    }
    for (i = 0u; i < pipeline->Patches; ++i)
    {
        PATCH_INPUT input = {&fixture.Vertices[i * pipeline->InputPoints], FIRST_PRIMITIVE + i};

        pipeline->Model(&input, &fixture.Expected[i]);
    }
    result = run_ls(pipeline, &fixture) || run_hs(pipeline, &fixture) || check_rings(pipeline, &fixture) ||
             run_ds(pipeline, &fixture, &vm) ||
             check_ds(pipeline, &fixture, &vm) ? -1 : 0;
    if (!result)
        result = check_ds_as_es(pipeline, &fixture) || check_ds_stream_output(pipeline, &fixture) ? -1 : 0;
    if (!result && pipeline->Ds == pipe_tri_ds_shex)
        result = check_pixel_shader(pipeline, &fixture);
done:
    Ps4GcnFreeProgram(&fixture.Ls);
    Ps4GcnFreeProgram(&fixture.Hs);
    Ps4GcnFreeProgram(&fixture.Ds);
    return result;
}

/* FXC gives instances only to fork phases, so turn the last ones into join phases. */
static int
test_join_instances(void)
{
    static uint32_t hs[ARRAY_SIZE(pipe_tri_hs_shex)];
    PIPELINE pipeline = g_Pipelines[0];
    uint32_t i, phases = 0u, ids = 0u;

    memcpy(hs, pipe_tri_hs_shex, sizeof(hs));
    for (i = 2u; i < hs[1]; i += (hs[i] >> 24) & 0x7fu)
    {
        uint32_t j;

        if (hs[i] == 0x01000073u && ++phases > 1u)
            hs[i] = 0x01000074u;
        if (hs[i] == 0x02000099u)
            hs[i] = 0x0200009au;
        for (j = i + 1u; j < i + ((hs[i] >> 24) & 0x7fu); ++j)
            if (hs[j] == 0x00017000u || hs[j] == 0x0001700au)
            {
                hs[j] += 0x1000u;
                ++ids;
            }
    }
    if (phases != 4u || ids != 9u)
    {
        fprintf(stderr, "FAIL [join instances]: %u phases, %u instance IDs\n", phases, ids);
        return -1;
    }
    pipeline.Name = "join instances";
    pipeline.Hs = hs;
    return test_pipeline(&pipeline);
}

/* Compile the tri hull shader after replacing one token sequence. */
static int
rejects_edit(const char *what, const uint32_t *find, const uint32_t *replace, uint32_t count)
{
    PS4_GCN_ADVANCED_STAGE_INFO hs, ds;
    PS4_GCN_TESS_LAYOUT layout;
    PS4_GCN_PROGRAM program = {0};
    uint32_t edited[ARRAY_SIZE(pipe_tri_hs_shex)];
    uint32_t length = ARRAY_SIZE(edited), i;
    int rejected;

    memcpy(edited, pipe_tri_hs_shex, sizeof(edited));
    for (i = 0u; i + count <= length && memcmp(edited + i, find, count * sizeof(*find)); ++i);
    if (i + count > length)
    {
        fprintf(stderr, "FAIL [%s]: the shader does not have these tokens\n", what);
        return -1;
    }
    memcpy(edited + i, replace, count * sizeof(*replace));
    rejected = Ps4GcnReadAdvancedStageInfo(edited, length, &hs) ||
               Ps4GcnReadAdvancedStageInfo(pipe_tri_ds_shex, ARRAY_SIZE(pipe_tri_ds_shex), &ds) ||
               Ps4GcnPlanTessLayout(&hs, &ds, &layout);
    if (!rejected)
        rejected = Ps4GcnCompileDxbcHs(edited, length, &layout, &program) != 0 && !program.Code &&
                   program.ErrorMsg[0];
    if (rejected)
        printf("PASS [%s]: %s\n", what, program.ErrorMsg[0] ? program.ErrorMsg : "stage information or linkage");
    Ps4GcnFreeProgram(&program);
    if (rejected)
        return 0;
    fprintf(stderr, "FAIL [%s]: accepted\n", what);
    return -1;
}

static int
rejects_ds(const char *what, uint32_t index, uint32_t expected, uint32_t replacement, const PS4_GCN_TESS_LAYOUT *layout)
{
    uint32_t edited[ARRAY_SIZE(pipe_tri_ds_shex)], i;
    PS4_GCN_PROGRAM program;
    int rejected;

    memcpy(edited, pipe_tri_ds_shex, sizeof(edited));
    for (i = 2u; i + 1u < ARRAY_SIZE(edited) && edited[i] != expected; ++i);
    if (edited[i] != expected)
    {
        fprintf(stderr, "FAIL [%s]: the shader does not have this token\n", what);
        return -1;
    }
    if (expected != replacement)
        edited[i + index] = replacement;
    rejected = Ps4GcnCompileDxbcDs(edited, ARRAY_SIZE(edited), NULL, 0u, 0u, 0u, layout, &program) != 0 &&
               !program.Code && program.ErrorMsg[0];
    if (rejected)
        printf("PASS [%s]: %s\n", what, program.ErrorMsg);
    else
        fprintf(stderr, "FAIL [%s]: accepted\n", what);
    Ps4GcnFreeProgram(&program);
    return rejected ? 0 : -1;
}

static int
test_ds_rejection(const PS4_GCN_TESS_LAYOUT *layout)
{
    enum { DomainDecl = 0x0001c072, PrimitiveDecl = 0x0000b000 };
    PS4_GCN_TESS_LAYOUT bad;
    PS4_GCN_PROGRAM program;
    int failures = 0;

    failures += rejects_ds("undeclared domain component", 0u, DomainDecl, 0x0001c032u, layout);
    failures += rejects_ds("domain component w", 0u, DomainDecl, 0x0001c0f2u, layout);
    failures += rejects_ds("instance ID in a domain shader", 0u, PrimitiveDecl, 0x00017000u, layout);
    failures += rejects_ds("domain shader of another domain", 0u, 0x01001095u, 0x01001895u, layout);
    failures += rejects_ds("control-point count of the HS", 0u, 0x01001893u, 0x01002093u, layout);
    bad = *layout;
    bad.PatchMask[4] = 3u;
    failures += rejects_ds("patch constant that is not in the ring", 0u, PrimitiveDecl, PrimitiveDecl, &bad);
    bad = *layout;
    bad.PointBytes += 16u;
    failures += rejects_ds("inconsistent point size", 0u, PrimitiveDecl, PrimitiveDecl, &bad);
    if (!Ps4GcnCompileDxbcDs(pipe_tri_vs_shex, ARRAY_SIZE(pipe_tri_vs_shex), NULL, 0u, 0u, 0u, layout, &program) ||
        !Ps4GcnCompileDxbc(pipe_tri_ds_shex, ARRAY_SIZE(pipe_tri_ds_shex), NULL, 0u, NULL, 0u, NULL, 0u, 0u, &program))
    {
        fprintf(stderr, "FAIL [shader type]: accepted\n");
        Ps4GcnFreeProgram(&program);
        --failures;
    }
    return failures;
}

static int
test_rejection(void)
{
    static const uint32_t input[] = {0x0400005fu, 0x00201032u, 4u, 1u}, other_input[] = {0x0400005fu, 0x00201032u, 4u, 5u};
    static const uint32_t output[] = {0x03000065u, 0x00102032u, 1u}, other_output[] = {0x03000065u, 0x00102032u, 5u};
    static const uint32_t point_id[] = {0x0200005fu, 0x00016000u}, fork_id[] = {0x0200005fu, 0x00017000u};
    static const uint32_t join_id[] = {0x0200005fu, 0x00018000u};
    static const uint32_t factor[] = {0x04000067u, 0x00102012u, 1u, 18u}, quad_factor[] = {0x04000067u, 0x00102012u, 1u, 12u};
    static const uint32_t duplicate_factor[] = {0x04000067u, 0x00102012u, 1u, 17u}, no_factor[] = {0x04000067u, 0x00102012u, 1u, 0u};
    static const uint32_t instances[] = {0x02000099u, 4u}, no_instances[] = {0x02000099u, 0u}, many_instances[] = {0x02000099u, 129u};
    static const uint32_t output_point[] = {0x0400005fu, 0x0021a012u, 3u, 2u}, other_output_point[] = {0x0400005fu, 0x0021a012u, 3u, 1u};
    static const uint32_t points[] = {0x01001894u}, fewer_points[] = {0x01001094u};
    PS4_GCN_ADVANCED_STAGE_INFO hs, ds;
    PS4_GCN_TESS_LAYOUT layout, bad;
    PS4_GCN_PROGRAM program;
    const uint32_t *tokens = pipe_tri_hs_shex, length = ARRAY_SIZE(pipe_tri_hs_shex);
    uint32_t i;
    int failures = 0;

    failures += rejects_edit("tess factor of the quad domain", factor, quad_factor, 4u);
    failures += rejects_edit("duplicate tess factor", factor, duplicate_factor, 4u);
    failures += rejects_edit("missing tess factor", factor, no_factor, 4u);
    failures += rejects_edit("zero phase instances", instances, no_instances, 2u);
    failures += rejects_edit("too many phase instances", instances, many_instances, 2u);
    failures += rejects_edit("join instance ID in a fork phase", fork_id, join_id, 2u);
    failures += rejects_edit("undeclared output point register", output_point, other_output_point, 4u);
    failures += rejects_edit("undeclared input register", input, other_input, 4u);
    failures += rejects_edit("output that the DS reads but the HS does not write", output, other_output, 3u);
    failures += rejects_edit("fork instance ID in the control-point phase", point_id, fork_id, 2u);
    failures += rejects_edit("control-point count of the DS", points, fewer_points, 1u);

    if (Ps4GcnReadAdvancedStageInfo(pipe_tri_hs_shex, ARRAY_SIZE(pipe_tri_hs_shex), &hs) ||
        Ps4GcnReadAdvancedStageInfo(pipe_tri_ds_shex, ARRAY_SIZE(pipe_tri_ds_shex), &ds) ||
        Ps4GcnPlanTessLayout(&hs, &ds, &layout))
        return failures - 1;
    for (i = 0u; i < 9u; ++i)
    {
        bad = layout;
        switch (i)
        {
            case 0u: ++bad.InputControlPoints; break;
            case 1u: --bad.OutputControlPoints; break;
            case 2u: bad.PointMask[1] = 15u; break; /* o1.zw does not exist. */
            case 3u: bad.PointSlot[2] = 0u; break;
            case 4u: bad.PatchMask[4] = 15u; break; /* o4.w does not exist. */
            case 5u: bad.PatchBytes -= 16u; break;
            case 6u: bad.HsPointMask[2] = 3u; break; /* A phase reads vocp2.z. */
            case 7u: bad.TessDomain = 3u; bad.FactorDwords = 6u; break;
            default: bad.Ls.VertexBytes += 16u; break;
        }
        if (!Ps4GcnCompileDxbcHs(tokens, length, &bad, &program) || program.Code)
        {
            fprintf(stderr, "FAIL [inconsistent layout %u]: accepted\n", i);
            Ps4GcnFreeProgram(&program);
            --failures;
        }
    }
    failures += test_ds_rejection(&layout);
    return failures;
}

/* ---- Boot probe of the miniport ---- */

enum { PROBE_WAVES = 4, PROBE_POINTS = 1024 };

typedef struct _PROBE_PIPELINE
{
    const char *Name;
    const uint32_t *Vs, *Hs, *Ds;
    uint32_t VsLength, HsLength, DsLength;
    PS4_GCN_TESS_LAYOUT Layout;
    PS4_GCN_PROGRAM Programs[3]; /* LS, HS, DS */
    uint32_t Partitioning, Topology;
} PROBE_PIPELINE;

#define PROBE_ENTRY(name, vs, hs, ds) \
    {name, SHADER(tess_probe_##vs), SHADER(tess_probe_##hs), SHADER(tess_probe_##ds), \
     LENGTH(tess_probe_##vs), LENGTH(tess_probe_##hs), LENGTH(tess_probe_##ds), {{0}}, {{0}}, 0u, 0u}

static PROBE_PIPELINE g_ProbePipelines[] = {
    PROBE_ENTRY("Fill", vs, fill_hs, fill_ds),
    PROBE_ENTRY("Quad", vs, quad_hs, quad_ds),
    PROBE_ENTRY("Tri", vs, tri_hs, tri_ds),
    PROBE_ENTRY("Line", vs, line_hs, line_ds),
    PROBE_ENTRY("Shared", vs, shared_hs, shared_ds),
    PROBE_ENTRY("Wide", wide_vs, wide_hs, wide_ds),
};
static const char *const g_ProbeStages[] = {"Ls", "Hs", "Ds"};
static PS4_GCN_PROGRAM g_ProbePs;

static int
compile_probe(void)
{
    uint32_t i;

    for (i = 0u; i < ARRAY_SIZE(g_ProbePipelines); ++i)
    {
        PROBE_PIPELINE *pipeline = &g_ProbePipelines[i];
        PS4_GCN_ADVANCED_STAGE_INFO hs, ds;

        if (Ps4GcnReadAdvancedStageInfo(pipeline->Hs, pipeline->HsLength, &hs) ||
            Ps4GcnReadAdvancedStageInfo(pipeline->Ds, pipeline->DsLength, &ds) ||
            Ps4GcnPlanTessLayout(&hs, &ds, &pipeline->Layout) ||
            Ps4GcnCompileDxbcLs(pipeline->Vs, pipeline->VsLength, NULL, 0u, &pipeline->Layout.Ls,
                                &pipeline->Programs[0]) ||
            Ps4GcnCompileDxbcHs(pipeline->Hs, pipeline->HsLength, &pipeline->Layout, &pipeline->Programs[1]) ||
            Ps4GcnCompileDxbcDs(pipeline->Ds, pipeline->DsLength, NULL, 0u, 0u, 0u, &pipeline->Layout,
                                &pipeline->Programs[2]))
        {
            fprintf(stderr, "FAIL: tessellation probe %s: %s%s%s\n", pipeline->Name, pipeline->Programs[0].ErrorMsg,
                    pipeline->Programs[1].ErrorMsg, pipeline->Programs[2].ErrorMsg);
            return -1;
        }
        pipeline->Partitioning = hs.TessPartitioning;
        pipeline->Topology = hs.TessOutputPrimitive;
        /* SV_Position is o0 and the color o1, the only parameter. */
        if (pipeline->Programs[2].ParamCount != 1u || pipeline->Programs[2].ParamRegMap[0] != 1u)
            return -1;
    }
    return Ps4GcnCompileDxbc(tess_probe_ps_shex, ARRAY_SIZE(tess_probe_ps_shex), NULL, 0u, NULL, 0u, NULL, 0u, 0u,
                             &g_ProbePs) || g_ProbePs.ParamCount != 1u || g_ProbePs.PsInputCntl[0] ? -1 : 0;
}

static void
print_probe_code(const char *name, const char *stage, const PS4_GCN_PROGRAM *program)
{
    uint32_t i;

    printf("\nstatic const ULONG Ps4TessProbe%s%sCode[] =\n{", name, stage);
    for (i = 0u; i < program->CodeDwords; ++i)
        printf("%s0x%08xUL,", i % 6u ? " " : "\n    ", program->Code[i]);
    printf("\n};\n");
}

/* Prints drivers/gpu/ps4gpu/ps4_gfx7_tess_probe_shaders.h. */
static int
emit_probe(void)
{
    uint32_t i, j;

    if (compile_probe())
        return 1;
    printf("/*\n"
           " * PROJECT:     LiberNT PS4 GPU miniport\n"
           " * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)\n"
           " * PURPOSE:     DXBC-compiled CIK stages of the private tessellation probe\n"
           " */\n\n"
           "/* Generated by ps4d3d11_tessellation_test --emit-tess-probe from\n"
           " * test_tess_probe.hlsl; the same test compares every array with the current\n"
           " * compiler output. */\n\n"
           "#pragma once\n");
    for (i = 0u; i < ARRAY_SIZE(g_ProbePipelines); ++i)
        for (j = 0u; j < 3u; ++j)
            print_probe_code(g_ProbePipelines[i].Name, g_ProbeStages[j], &g_ProbePipelines[i].Programs[j]);
    print_probe_code("", "Ps", &g_ProbePs);
    printf("\ntypedef struct _PS4_TESS_PROBE_SHADER\n{\n"
           "    const ULONG *Code;\n"
           "    ULONG Bytes, Rsrc1, Rsrc2;\n"
           "} PS4_TESS_PROBE_SHADER;\n\n"
           "typedef struct _PS4_TESS_PROBE_PIPELINE\n{\n"
           "    PS4_TESS_PROBE_SHADER Stages[3]; /* LS, HS, DS */\n"
           "    ULONG InputPoints, OutputPoints;\n"
           "    ULONG Domain, Partitioning, Topology; /* D3D11 token values. */\n"
           "    ULONG FactorDwords, LdsBytesPerPatch, OffchipBytesPerPatch;\n"
           "    BOOLEAN UsesPrimitiveId;\n"
           "} PS4_TESS_PROBE_PIPELINE;\n\n"
           "static const PS4_TESS_PROBE_PIPELINE Ps4TessProbePipelines[] =\n{\n");
    for (i = 0u; i < ARRAY_SIZE(g_ProbePipelines); ++i)
    {
        const PROBE_PIPELINE *pipeline = &g_ProbePipelines[i];

        printf("    {{");
        for (j = 0u; j < 3u; ++j)
            printf("%s{Ps4TessProbe%s%sCode, sizeof(Ps4TessProbe%s%sCode), 0x%08xUL, 0x%08xUL}", j ? ",\n      " : "",
                   pipeline->Name, g_ProbeStages[j], pipeline->Name, g_ProbeStages[j],
                   pipeline->Programs[j].PgmRsrc1, pipeline->Programs[j].PgmRsrc2);
        printf("},\n     %uUL, %uUL, %uUL, %uUL, %uUL, %uUL, %uUL, %uUL, %s},\n",
               pipeline->Layout.InputControlPoints, pipeline->Layout.OutputControlPoints,
               pipeline->Layout.TessDomain, pipeline->Partitioning, pipeline->Topology,
               pipeline->Layout.FactorDwords, pipeline->Layout.LdsBytesPerPatch,
               pipeline->Layout.OffchipBytesPerPatch, pipeline->Layout.UsesPrimitiveId ? "TRUE" : "FALSE");
    }
    printf("};\n\n"
           "static const PS4_TESS_PROBE_SHADER Ps4TessProbePs =\n"
           "    {Ps4TessProbePsCode, sizeof(Ps4TessProbePsCode), 0x%08xUL, 0x%08xUL};\n\n"
           "#define PS4_TESS_PROBE_PS_INPUT_ENA 0x%xUL\n",
           g_ProbePs.PgmRsrc1, g_ProbePs.PgmRsrc2, g_ProbePs.PsInputEna);
    printf("#define PS4_TESS_PROBE_FILL   0UL\n"
           "#define PS4_TESS_PROBE_QUAD   1UL\n"
           "#define PS4_TESS_PROBE_TRI    2UL\n"
           "#define PS4_TESS_PROBE_LINE   3UL\n"
           "#define PS4_TESS_PROBE_SHARED 4UL\n"
           "#define PS4_TESS_PROBE_WIDE   5UL\n");
    return 0;
}

/* ---- A GS and stream output behind the probe pipelines ---- */

enum { ES_RING_DESCRIPTOR = 0xa0 }; /* PS4_3D_VS_SO_DESC_OFFSET */

static const char *const g_GeometryNames[] = {
    "FILL_ES", "FILL_GS", "FILL_COPY", "FILL_COPY_SO", "FILL_SO", "SHARED_ES", "SHARED_GS", "SHARED_COPY",
};
static PS4_GCN_PROGRAM g_Geometry[ARRAY_SIZE(g_GeometryNames)];
static PS4_GCN_POINT_GS_LAYOUT g_GeometryLayout;

/* The color in slot 0 and its first component in slot 3. */
static const PS4_GCN_SO_ENTRY g_ProbeSoEntries[] = {{0u, 0u, 1u, 15u}, {0u, 3u, 1u, 1u}};
static const uint32_t g_ProbeSoStrides[PS4_GCN_SO_SLOTS] = {16u, 0u, 0u, 4u};

static int
compile_probe_geometry(void)
{
    const PROBE_PIPELINE *fill = &g_ProbePipelines[PS4_TESS_PROBE_FILL];
    const PROBE_PIPELINE *shared = &g_ProbePipelines[PS4_TESS_PROBE_SHARED];
    PS4_GCN_POINT_GS_LAYOUT layout;
    PS4_GCN_PROGRAM gs;
    uint32_t i;
    int same;

    if (Ps4GcnCompileDxbcPointGs(tess_probe_fill_gs_shex, ARRAY_SIZE(tess_probe_fill_gs_shex), &g_GeometryLayout,
                                 &g_Geometry[PS4_TESS_GS_PROBE_FILL_GS], &g_Geometry[PS4_TESS_GS_PROBE_FILL_COPY]) ||
        Ps4GcnCompileDxbcDsEs(fill->Ds, fill->DsLength, 0u, &fill->Layout, &g_GeometryLayout, ES_RING_DESCRIPTOR,
                              &g_Geometry[PS4_TESS_GS_PROBE_FILL_ES]) ||
        Ps4GcnCompileDxbcGsStreamOutput(tess_probe_fill_gs_shex, ARRAY_SIZE(tess_probe_fill_gs_shex),
                                        g_ProbeSoEntries, ARRAY_SIZE(g_ProbeSoEntries), g_ProbeSoStrides,
                                        PS4_GCN_SO_SLOTS, 0u, &layout, &gs,
                                        &g_Geometry[PS4_TESS_GS_PROBE_FILL_COPY_SO]))
        return -1;
    same = gs.CodeBytes == g_Geometry[PS4_TESS_GS_PROBE_FILL_GS].CodeBytes &&
           !memcmp(gs.Code, g_Geometry[PS4_TESS_GS_PROBE_FILL_GS].Code, gs.CodeBytes) &&
           !memcmp(&layout, &g_GeometryLayout, sizeof(layout));
    Ps4GcnFreeProgram(&gs);
    if (!same ||
        Ps4GcnCompileDxbcDsSo(fill->Ds, fill->DsLength, NULL, 0u, 0u, 0u, g_ProbeSoEntries,
                              ARRAY_SIZE(g_ProbeSoEntries), g_ProbeSoStrides, &fill->Layout,
                              &g_Geometry[PS4_TESS_GS_PROBE_FILL_SO]) ||
        Ps4GcnCompileDxbcPointGs(tess_probe_shared_gs_shex, ARRAY_SIZE(tess_probe_shared_gs_shex), &layout,
                                 &g_Geometry[PS4_TESS_GS_PROBE_SHARED_GS],
                                 &g_Geometry[PS4_TESS_GS_PROBE_SHARED_COPY]) ||
        /* Both read and write a position and a color, so one ring size fits. */
        !layout.UsesPrimitiveId || (layout.UsesPrimitiveId = 0u, memcmp(&layout, &g_GeometryLayout, sizeof(layout))) ||
        Ps4GcnCompileDxbcDsEs(shared->Ds, shared->DsLength, 0u, &shared->Layout, &layout, ES_RING_DESCRIPTOR,
                              &g_Geometry[PS4_TESS_GS_PROBE_SHARED_ES]))
        return -1;
    for (i = 0u; i < ARRAY_SIZE(g_Geometry); ++i)
        /* The shaders that export have the color as their only parameter. */
        if (g_Geometry[i].Stage == PS4_GCN_STAGE_VS && g_Geometry[i].ParamCount != 1u)
            return -1;
    return 0;
}

/* Prints drivers/gpu/ps4gpu/ps4_gfx7_tess_gs_probe_shaders.h. */
static int
emit_probe_geometry(void)
{
    uint32_t i, j;

    if (compile_probe() || compile_probe_geometry())
        return 1;
    printf("/*\n"
           " * PROJECT:     LiberNT PS4 GPU miniport\n"
           " * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)\n"
           " * PURPOSE:     DXBC-compiled CIK stages behind the patches of the tessellation probe\n"
           " */\n\n"
           "/* Generated by ps4d3d11_tessellation_test --emit-tess-gs-probe from\n"
           " * test_tess_probe.hlsl; the same test compares every array with the current\n"
           " * compiler output. */\n\n"
           "#pragma once\n\n"
           "#define PS4_TESS_GS_PROBE_ES_ITEM_DWORDS %uUL\n"
           "#define PS4_TESS_GS_PROBE_VERTEX_DWORDS  %uUL\n"
           "#define PS4_TESS_GS_PROBE_MAX_VERTICES   %uUL\n",
           g_GeometryLayout.EsItemDwords, g_GeometryLayout.GsVertexDwords, g_GeometryLayout.MaxVertices);
    for (i = 0u; i < ARRAY_SIZE(g_Geometry); ++i)
    {
        printf("\nstatic const ULONG Ps4TessGsProbeCode%u[] = /* %s */\n{", i, g_GeometryNames[i]);
        for (j = 0u; j < g_Geometry[i].CodeDwords; ++j)
            printf("%s0x%08xUL,", j % 6u ? " " : "\n    ", g_Geometry[i].Code[j]);
        printf("\n};\n");
    }
    printf("\nenum\n{\n");
    for (i = 0u; i < ARRAY_SIZE(g_Geometry); ++i)
        printf("    PS4_TESS_GS_PROBE_%s,\n", g_GeometryNames[i]);
    printf("    PS4_TESS_GS_PROBE_SHADERS\n};\n\n"
           "static const PS4_TESS_PROBE_SHADER Ps4TessGsProbeShaders[PS4_TESS_GS_PROBE_SHADERS] =\n{\n");
    for (i = 0u; i < ARRAY_SIZE(g_Geometry); ++i)
        printf("    {Ps4TessGsProbeCode%u, sizeof(Ps4TessGsProbeCode%u), 0x%08xUL, 0x%08xUL},\n", i, i,
               g_Geometry[i].PgmRsrc1, g_Geometry[i].PgmRsrc2);
    printf("};\n");
    return 0;
}

static int
probe_shader_matches(const PS4_TESS_PROBE_SHADER *shader, const PS4_GCN_PROGRAM *program)
{
#ifdef GCN_FIRST_LAYOUT
    (void)shader; (void)program;
    return 1; /* The fixtures hold the code of the fixed register layout. */
#else
    return shader->Bytes == program->CodeBytes && !memcmp(shader->Code, program->Code, program->CodeBytes) &&
           shader->Rsrc1 == program->PgmRsrc1 && shader->Rsrc2 == program->PgmRsrc2;
#endif
}

/* The waves of one stage of one thread group. They share LDS and meet at the barriers. */
static int
run_probe_waves(GCN2_SEM_VM *vm, uint32_t waves, uint8_t *lds)
{
    uint32_t wave, ended = 0u;

    while (ended < waves)
        for (ended = 0u, wave = 0u; wave < waves; ++wave)
        {
            if (!vm[wave].Ended)
            {
                memcpy(vm[wave].Lds, lds, sizeof(vm[wave].Lds));
                if (Gcn2SemRun(&vm[wave]))
                {
                    fprintf(stderr, "FAIL: tessellation probe: %s\n", Gcn2SemError(&vm[wave]));
                    return -1;
                }
                memcpy(lds, vm[wave].Lds, sizeof(vm[wave].Lds));
            }
            ended += vm[wave].Ended != 0;
        }
    return 0;
}

/* The fixed-function tessellator for whole factors, from the D3D11 specification. FILL and
 * SHARED evaluate the pixel centers instead, because their triangles cover the domain. */
static uint32_t
probe_domain_points(const PS4_TESS_PROBE_CASE *model, const float *factors, float points[PROBE_POINTS][2])
{
    uint32_t count = 0u, i, j, f[6] = {0u};

#define ADD_POINT(u, v) (points[count][0] = (float)(u), points[count][1] = (float)(v), ++count)
    for (i = 0u; i < Ps4TessProbePipelines[model->Pipeline].FactorDwords; ++i)
        f[i] = (uint32_t)factors[i];
    switch (Ps4TessProbePipelines[model->Pipeline].Domain)
    {
        case 1u: /* The ring has detail in front of density. */
            for (i = 0u; i < f[1]; ++i)
                for (j = 0u; j <= f[0]; ++j)
                    ADD_POINT((double)j / f[0], (double)i / f[1]);
            return count;
        case 2u:
            if (!f[0] || !f[1] || !f[2])
                return 0u;
            if (model->Pipeline == PS4_TESS_PROBE_SHARED)
            {
                for (i = 0u; i < 8u; ++i)
                    for (j = 0u; j < 8u; ++j)
                        if ((i + 0.5) / 6.5 + (j + 0.5) / 6.5 < 1.0)
                            ADD_POINT((i + 0.5) / 6.5, (j + 0.5) / 6.5);
                return count;
            }
            for (i = 0u; i <= f[0]; ++i)
                ADD_POINT(0.0, (double)i / f[0]);
            for (i = 0u; i <= f[1]; ++i)
                ADD_POINT((double)i / f[1], 0.0);
            for (i = 0u; i <= f[2]; ++i)
                ADD_POINT((double)i / f[2], 1.0 - (double)i / f[2]);
            if (f[3] != 3u)
                return 0u;
            ADD_POINT(2.0 / 9.0, 2.0 / 9.0);
            ADD_POINT(5.0 / 9.0, 2.0 / 9.0);
            ADD_POINT(2.0 / 9.0, 5.0 / 9.0);
            return count;
        default:
            if (!f[0] || !f[1] || !f[2] || !f[3])
                return 0u;
            if (model->Pipeline == PS4_TESS_PROBE_FILL)
            {
                for (i = 0u; i < 16u; ++i)
                    ADD_POINT((i % 4u + 0.5) / 4.0, (i / 4u + 0.5) / 4.0);
                return count;
            }
            for (i = 0u; i < 2u; ++i)
            {
                for (j = 0u; j <= f[i * 2u]; ++j)
                    ADD_POINT(i, (double)j / f[i * 2u]);
                for (j = 0u; j <= f[i * 2u + 1u]; ++j)
                    ADD_POINT((double)j / f[i * 2u + 1u], i);
            }
            for (i = 1u; i < f[4]; ++i)
                for (j = 1u; j < f[5]; ++j)
                    ADD_POINT((double)i / f[4], (double)j / f[5]);
            return count;
    }
#undef ADD_POINT
}

/* Draws the domain points of one patch into the target. */
static int
draw_probe_patch(const PS4_TESS_PROBE_CASE *model, const PROBE_PIPELINE *pipeline, uint32_t *offchip, size_t offchip_bytes,
                 uint32_t patches, uint32_t patch, uint32_t primitive, const float *factors, uint32_t *target)
{
    static GCN2_SEM_VM vm;
    static float points[PROBE_POINTS][2];
    const uint32_t count = probe_domain_points(model, factors, points);
    uint32_t first, lane, descriptor[4], k;

    buffer_descriptor(descriptor, OFFCHIP_BASE, 0u, (uint32_t)offchip_bytes);
    for (first = 0u; first < count; first += WAVE_LANES)
    {
        const uint32_t lanes = count - first < WAVE_LANES ? count - first : WAVE_LANES;

        Gcn2SemInit(&vm, pipeline->Programs[2].Code, pipeline->Programs[2].CodeDwords, wave_mask(lanes));
        if (Gcn2SemMapMemory(&vm, OFFCHIP_BASE, offchip, offchip_bytes, 0))
            return -1;
        Gcn2SemSetSgprs(&vm, 6u, descriptor, 4u);
        vm.Sgprs[10] = patches;
        vm.Sgprs[16] = 0xdeadu; /* Stream-output slot of a hardware VS. */
        vm.Sgprs[17] = OFFCHIP_GROUP_OFFSET;
        for (lane = 0u; lane < lanes; ++lane)
        {
            Gcn2SemSetLaneVgpr(&vm, 0u, lane, float_bits(points[first + lane][0]));
            Gcn2SemSetLaneVgpr(&vm, 1u, lane, float_bits(points[first + lane][1]));
            Gcn2SemSetLaneVgpr(&vm, 2u, lane, patch);
            /* The hardware loads v3 only when VGPR_COMP_CNT is 3. */
            Gcn2SemSetLaneVgpr(&vm, 3u, lane,
                               ((pipeline->Programs[2].PgmRsrc1 >> 24) & 3u) == 3u ? primitive : 0xdeadu);
        }
        if (Gcn2SemRun(&vm))
        {
            fprintf(stderr, "FAIL [%s]: DS %s\n", model->Name, Gcn2SemError(&vm));
            return -1;
        }
        for (lane = 0u; lane < lanes; ++lane)
        {
            float position[4], x, y;

            memcpy(position, vm.Exports[12][lane], sizeof(position));
            x = (position[0] + 1.0f) * (PS4_TESS_PROBE_WIDTH / 2.0f);
            y = (1.0f - position[1]) * (PS4_TESS_PROBE_HEIGHT / 2.0f);
            /* Every sample is a pixel center, so that a point covers exactly this pixel. */
            if (x < 0.0f || y < 0.0f || x >= PS4_TESS_PROBE_WIDTH || y >= PS4_TESS_PROBE_HEIGHT || position[3] != 1.0f ||
                fabsf(x - floorf(x) - 0.5f) > 0.01f || fabsf(y - floorf(y) - 0.5f) > 0.01f)
            {
                fprintf(stderr, "FAIL [%s]: patch %u at %f, %f\n", model->Name, primitive, x, y);
                return -1;
            }
            for (k = 0u; k < 4u; ++k)
                target[((uint32_t)y * PS4_TESS_PROBE_PITCH + (uint32_t)x) * 4u + k] = vm.Exports[32][lane][k];
        }
    }
    return 0;
}

/* Runs a probe case as the hardware should and applies the check of the miniport. */
static int
test_probe_case(const PS4_TESS_PROBE_CASE *model)
{
    static GCN2_SEM_VM vm[PROBE_WAVES];
    static uint8_t lds[GCN2_SEM_LDS_BYTES];
    static uint32_t offchip[PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES / 4u + 128u], factors[256];
    static uint32_t target[PS4_TESS_PROBE_TARGET_BYTES / 4u];
    const PROBE_PIPELINE *pipeline = &g_ProbePipelines[model->Pipeline];
    const PS4_GCN_TESS_LAYOUT *layout = &pipeline->Layout;
    const uint32_t patches = Ps4Gfx7PlanTessPatches(layout->InputControlPoints, layout->OutputControlPoints,
                                                    layout->LdsBytesPerPatch, layout->OffchipBytesPerPatch);
    const uint32_t lds_bytes = Ps4Gfx7TessLdsUnits(patches, layout->LdsBytesPerPatch) * PS4_GFX7_TESS_LDS_UNIT_BYTES;
    uint32_t first, i, wave, lane, descriptor[4], bad, expected, written, errors;

    for (i = 0u; i < ARRAY_SIZE(target); ++i)
        target[i] = PS4_TESS_PROBE_GUARD;
    for (first = 0u; first < model->Patches; first += patches)
    {
        const uint32_t count = model->Patches - first < patches ? model->Patches - first : patches;
        const uint32_t vertices = count * layout->InputControlPoints, points = count * layout->OutputControlPoints;
        const uint32_t ls_waves = (vertices + WAVE_LANES - 1u) / WAVE_LANES;
        const uint32_t hs_waves = (points + WAVE_LANES - 1u) / WAVE_LANES;

        if (!patches || ls_waves > PROBE_WAVES || hs_waves > PROBE_WAVES)
            return -1;
        memset(lds, 0xcd, sizeof(lds));
        memset(offchip, 0xcd, sizeof(offchip));
        memset(factors, 0xcd, sizeof(factors));
        for (wave = 0u; wave < ls_waves; ++wave)
        {
            Gcn2SemInit(&vm[wave], pipeline->Programs[0].Code, pipeline->Programs[0].CodeDwords,
                        wave_mask(vertices - wave * WAVE_LANES));
            for (lane = 0u; lane < WAVE_LANES; ++lane)
            {
                Gcn2SemSetLaneVgpr(&vm[wave], 0u, lane, first * layout->InputControlPoints + wave * WAVE_LANES + lane);
                Gcn2SemSetLaneVgpr(&vm[wave], 1u, lane, wave * WAVE_LANES + lane);
            }
        }
        if (run_probe_waves(vm, ls_waves, lds))
            return -1;
        for (wave = 0u; wave < hs_waves; ++wave)
        {
            Gcn2SemInit(&vm[wave], pipeline->Programs[1].Code, pipeline->Programs[1].CodeDwords,
                        wave_mask(points - wave * WAVE_LANES));
            vm[wave].StopAtBarrier = 1;
            if (Gcn2SemMapMemory(&vm[wave], OFFCHIP_BASE, offchip, sizeof(offchip), 1) ||
                Gcn2SemMapMemory(&vm[wave], FACTOR_BASE, factors, sizeof(factors), 1))
                return -1;
            buffer_descriptor(descriptor, OFFCHIP_BASE, 0u, sizeof(offchip));
            Gcn2SemSetSgprs(&vm[wave], 6u, descriptor, 4u);
            buffer_descriptor(descriptor, FACTOR_BASE, 0u, sizeof(factors));
            Gcn2SemSetSgprs(&vm[wave], 10u, descriptor, 4u);
            vm[wave].Sgprs[14] = patches;
            vm[wave].Sgprs[16] = OFFCHIP_GROUP_OFFSET;
            vm[wave].Sgprs[17] = FACTOR_GROUP_OFFSET;
            for (lane = 0u; lane < WAVE_LANES; ++lane)
            {
                const uint32_t thread = wave * WAVE_LANES + lane, patch = thread / layout->OutputControlPoints;

                Gcn2SemSetLaneVgpr(&vm[wave], 0u, lane, first + patch);
                Gcn2SemSetLaneVgpr(&vm[wave], 1u, lane, patch | ((thread % layout->OutputControlPoints) << 8));
            }
        }
        if (run_probe_waves(vm, hs_waves, lds))
            return -1;
        /* Neither stage may leave the allocated LDS or the off-chip block. */
        for (i = lds_bytes; i < sizeof(lds); ++i)
            if (lds[i] != 0xcd)
                return -1;
        for (i = 0u; i < ARRAY_SIZE(offchip); ++i)
            if (offchip[i] != (uint32_t)GUARD &&
                (i < OFFCHIP_GROUP_OFFSET / 4u ||
                 i >= (OFFCHIP_GROUP_OFFSET + PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES) / 4u))
                return -1;
        if (factors[FACTOR_GROUP_OFFSET / 4u] != PS4_TESS_PROBE_CONTROL_WORD)
            return -1;
        for (i = 0u; i < count; ++i)
        {
            const uint32_t *ring = factors + FACTOR_GROUP_OFFSET / 4u + 1u + i * layout->FactorDwords;
            float values[6];
            uint32_t f;

            for (f = 0u; f < layout->FactorDwords; ++f)
                if (ring[f] != Ps4TessProbeFloatBits(Ps4TessProbeFactor(model, first + i, f)))
                {
                    fprintf(stderr, "FAIL [%s]: patch %u factor %u = 0x%08x\n", model->Name, first + i, f, ring[f]);
                    return -1;
                }
            memcpy(values, ring, layout->FactorDwords * sizeof(values[0]));
            if (draw_probe_patch(model, pipeline, offchip, sizeof(offchip), patches, i, first + i, values, target))
                return -1;
        }
    }
    errors = Ps4TessProbeCheckTarget(model, target, &bad, &expected, &written);
    if (errors || written < model->Patches)
    {
        fprintf(stderr, "FAIL [%s]: %u wrong DWORDs, first %u = 0x%08x, expected 0x%08x; %u pixels\n", model->Name, errors,
                bad, target[bad], expected, written);
        return -1;
    }
    return 0;
}

static int
test_probe_geometry(void)
{
    uint32_t i, matches = ARRAY_SIZE(g_Geometry) == PS4_TESS_GS_PROBE_SHADERS;

    if (compile_probe_geometry())
        return -1;
    for (i = 0u; i < ARRAY_SIZE(g_Geometry); ++i)
    {
        matches = matches && probe_shader_matches(&Ps4TessGsProbeShaders[i], &g_Geometry[i]);
        Ps4GcnFreeProgram(&g_Geometry[i]);
    }
    if (matches && g_GeometryLayout.EsItemDwords == PS4_TESS_GS_PROBE_ES_ITEM_DWORDS &&
        g_GeometryLayout.GsVertexDwords == PS4_TESS_GS_PROBE_VERTEX_DWORDS &&
        g_GeometryLayout.MaxVertices == PS4_TESS_GS_PROBE_MAX_VERTICES && g_GeometryLayout.InputVertices == 3u &&
        g_GeometryLayout.OutputPrimitive == 2u && g_GeometryLayout.Instances == 1u && !g_GeometryLayout.OutputFlags)
        return 0;
    /* Regenerate the header with --emit-tess-gs-probe if this fails. */
    fprintf(stderr, "FAIL: geometry behind the tessellation probe differs from the compiler output\n");
    return -1;
}

static int
test_probe(void)
{
    uint32_t i, j;
    int failures = 0;

    if (compile_probe())
        return -1;
    if (ARRAY_SIZE(g_ProbePipelines) != ARRAY_SIZE(Ps4TessProbePipelines))
        return -1;
    for (i = 0u; i < ARRAY_SIZE(g_ProbePipelines); ++i)
    {
        const PROBE_PIPELINE *pipeline = &g_ProbePipelines[i];
        const PS4_TESS_PROBE_PIPELINE *fixture = &Ps4TessProbePipelines[i];
        int matches = fixture->InputPoints == pipeline->Layout.InputControlPoints &&
                      fixture->OutputPoints == pipeline->Layout.OutputControlPoints &&
                      fixture->Domain == pipeline->Layout.TessDomain &&
                      fixture->Partitioning == pipeline->Partitioning && fixture->Topology == pipeline->Topology &&
                      fixture->FactorDwords == pipeline->Layout.FactorDwords &&
                      fixture->LdsBytesPerPatch == pipeline->Layout.LdsBytesPerPatch &&
                      fixture->OffchipBytesPerPatch == pipeline->Layout.OffchipBytesPerPatch &&
                      fixture->UsesPrimitiveId == pipeline->Layout.UsesPrimitiveId;

        for (j = 0u; j < 3u; ++j)
            matches = matches && probe_shader_matches(&fixture->Stages[j], &pipeline->Programs[j]);
        if (!matches)
        {
            /* Regenerate the header with --emit-tess-probe if this fails. */
            fprintf(stderr, "FAIL: tessellation probe %s differs from the compiler output\n", pipeline->Name);
            ++failures;
        }
    }
    if (!probe_shader_matches(&Ps4TessProbePs, &g_ProbePs) || PS4_TESS_PROBE_PS_INPUT_ENA != g_ProbePs.PsInputEna)
        ++failures;
    for (i = 0u; i < ARRAY_SIZE(Ps4TessProbeCases); ++i)
        failures += test_probe_case(&Ps4TessProbeCases[i]) != 0;
    failures += test_probe_geometry() != 0;
    for (i = 0u; i < ARRAY_SIZE(g_ProbePipelines); ++i)
        for (j = 0u; j < 3u; ++j)
            Ps4GcnFreeProgram(&g_ProbePipelines[i].Programs[j]);
    Ps4GcnFreeProgram(&g_ProbePs);
    return failures;
}

int
main(int argc, char **argv)
{
    uint32_t i, ch;
    int failures = 0;

    if (argc == 2 && !strcmp(argv[1], "--emit-tess-probe"))
        return emit_probe();
    if (argc == 2 && !strcmp(argv[1], "--emit-tess-gs-probe"))
        return emit_probe_geometry();
    for (i = 0u; i < 8u; ++i)
        for (ch = 0u; ch < 4u; ++ch)
        {
            g_MoreConstants[i][ch] = (float)(100u * i + ch);
            g_Values[i][ch] = (float)(i * 3u + ch) - 8.0f;
        }
    for (i = 0u; i < ARRAY_SIZE(g_Pipelines); ++i)
        failures += test_pipeline(&g_Pipelines[i]) != 0;
    failures += test_join_instances() != 0;
    failures += test_rejection() != 0;
    failures += test_probe() != 0;
    if (failures)
    {
        fprintf(stderr, "=== %d tessellation test failure(s) ===\n", failures);
        return 1;
    }
    puts("=== Tessellation suite: LS, HS, DS and PS matched the CPU model ===");
    return 0;
}
