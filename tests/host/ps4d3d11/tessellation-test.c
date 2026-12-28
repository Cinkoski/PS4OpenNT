/*
 * PROJECT:     PS4 OpenNT host tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Execute translated tessellation pipelines and compare the rings
 *              with a CPU model
 */

#include "dxbc_gcn.h"
#include "gcn2-semantic-vm.h"
#include "test_tess_pipeline_shex.h"
#include "test_tessellation_shex.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

enum
{
    MAX_POINTS = 32,
    MAX_REGISTERS = 8,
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
} PIPELINE;

typedef struct _FIXTURE
{
    PS4_GCN_TESS_LAYOUT Layout;
    PS4_GCN_PROGRAM Ls, Hs;
    float Vertices[MAX_PATCHES * MAX_POINTS][MAX_REGISTERS][4];
    PATCH_OUTPUT Expected[MAX_PATCHES];
    uint32_t Offchip[8192], Factors[160];
    uint8_t Lds[GCN2_SEM_LDS_BYTES];
} FIXTURE;

static const CONSTANTS g_Constants = {{2.0f, 3.0f, 1.0f, 0.5f}, 1u, 3u, 20.0f, 0.0f};
static float g_MoreConstants[8][4], g_Values[8][4];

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

#define SHADER(name) name##_shex
#define LENGTH(name) ARRAY_SIZE(name##_shex)
#define PIPELINE_ENTRY(name, vs, hs, ds, registers, inputs, outputs, patches, model) \
    {name, SHADER(vs), SHADER(hs), SHADER(ds), LENGTH(vs), LENGTH(hs), LENGTH(ds), \
     registers, inputs, outputs, patches, model}

static const PIPELINE g_Pipelines[] = {
    /* Patch 21 is in both waves, so its patch constants need the barrier. */
    PIPELINE_ENTRY("tri 4 -> 3", pipe_tri_vs, pipe_tri_hs, pipe_tri_ds, 3u, 4u, 3u, 24u, tri_model),
    PIPELINE_ENTRY("tri with a join phase", pipe_tri_vs, pipe_tri_join_hs, pipe_tri_ds, 3u, 4u, 3u, 7u,
                   tri_join_model),
    PIPELINE_ENTRY("quad 4 -> 4", pipe_quad_vs, pipe_quad_hs, pipe_quad_ds, 5u, 4u, 4u, 5u, quad_model),
    PIPELINE_ENTRY("quad copy in tokens", pipe_quad_vs, pipe_quad_pass_hs, pipe_quad_ds, 5u, 4u, 4u, 3u,
                   quad_pass_model),
    PIPELINE_ENTRY("isoline 4 -> 4", pipe_line_vs, pipe_line_hs, pipe_line_ds, 2u, 4u, 4u, 8u, line_model),
    PIPELINE_ENTRY("isoline 32 -> 32", pipe_line_vs, pipe_line32_hs, pipe_line32_ds, 2u, 32u, 32u, 2u, line32_model),
    PIPELINE_ENTRY("isoline 32 -> 1", pipe_line_vs, pipe_single_hs, pipe_single_ds, 2u, 32u, 1u, 4u, single_model),
    PIPELINE_ENTRY("canonical isoline", pipe_line_vs, isoline_hs, isoline_ds, 2u, 2u, 2u, 3u, canonical_line_model),
    PIPELINE_ENTRY("canonical tri", pipe_line_vs, tri_hs, tri_ds, 2u, 3u, 3u, 3u, canonical_tri_model),
    PIPELINE_ENTRY("canonical quad", pipe_line_vs, quad_hs, quad_ds, 2u, 4u, 4u, 3u, canonical_quad_model),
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

static int
test_pipeline(const PIPELINE *pipeline)
{
    static FIXTURE fixture;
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
        Ps4GcnCompileDxbcHs(pipeline->Hs, pipeline->HsLength, &fixture.Layout, &fixture.Hs))
    {
        fprintf(stderr, "FAIL [%s]: compile: %s%s\n", pipeline->Name, fixture.Ls.ErrorMsg, fixture.Hs.ErrorMsg);
        goto done;
    }
    for (i = 0u; i < pipeline->Patches; ++i)
    {
        PATCH_INPUT input = {&fixture.Vertices[i * pipeline->InputPoints], FIRST_PRIMITIVE + i};

        pipeline->Model(&input, &fixture.Expected[i]);
    }
    result = run_ls(pipeline, &fixture) || run_hs(pipeline, &fixture) || check_rings(pipeline, &fixture) ? -1 : 0;
done:
    Ps4GcnFreeProgram(&fixture.Ls);
    Ps4GcnFreeProgram(&fixture.Hs);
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
    return failures;
}

int
main(void)
{
    uint32_t i, ch;
    int failures = 0;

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
    if (failures)
    {
        fprintf(stderr, "=== %d tessellation test failure(s) ===\n", failures);
        return 1;
    }
    puts("=== Tessellation suite: LS and HS matched the CPU model ===");
    return 0;
}
