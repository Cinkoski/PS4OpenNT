/*
 * PROJECT:     PS4 OpenNT host tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Execute translated tessellation pipelines and compare the rings
 *              with a CPU model
 */

#include "dxbc_gcn.h"
#include "gcn2-semantic-vm.h"
#include "test_tess_pipeline_shex.h"

#include <stdio.h>
#include <string.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

enum
{
    MAX_POINTS = 32,
    MAX_REGISTERS = 8,
    MAX_PATCHES = 8,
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
    uint32_t OffchipDwords, FactorDwords;
    uint32_t Offchip[8192], Factors[64];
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

static void
tri_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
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
}

static void
quad_pass_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    copy_points(input, output, 4u);
}

static void
line_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    copy_points(input, output, 4u);
}

static void
line32_model(const PATCH_INPUT *input, PATCH_OUTPUT *output)
{
    copy_points(input, output, 32u);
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
}

#define SHADER(name) pipe_##name##_shex
#define LENGTH(name) ARRAY_SIZE(pipe_##name##_shex)
#define PIPELINE_ENTRY(name, vs, hs, ds, registers, inputs, outputs, patches, model) \
    {name, SHADER(vs), SHADER(hs), SHADER(ds), LENGTH(vs), LENGTH(hs), LENGTH(ds), \
     registers, inputs, outputs, patches, model}

static const PIPELINE g_Pipelines[] = {
    PIPELINE_ENTRY("tri 4 -> 3", tri_vs, tri_hs, tri_ds, 3u, 4u, 3u, 5u, tri_model),
    PIPELINE_ENTRY("quad 4 -> 4", quad_vs, quad_hs, quad_ds, 5u, 4u, 4u, 5u, quad_model),
    PIPELINE_ENTRY("quad copy in tokens", quad_vs, quad_pass_hs, quad_ds, 5u, 4u, 4u, 3u, quad_pass_model),
    PIPELINE_ENTRY("isoline 4 -> 4", line_vs, line_hs, line_ds, 2u, 4u, 4u, 8u, line_model),
    PIPELINE_ENTRY("isoline 32 -> 32", line_vs, line32_hs, line32_ds, 2u, 32u, 32u, 2u, line32_model),
    PIPELINE_ENTRY("isoline 32 -> 1", line_vs, single_hs, single_ds, 2u, 32u, 1u, 4u, single_model),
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
run_hs(const PIPELINE *pipeline, FIXTURE *fixture)
{
    static GCN2_SEM_VM vm;
    static uint32_t table[0x800 / 4];
    const uint32_t lanes = pipeline->Patches * pipeline->OutputPoints;
    uint32_t lane, descriptor[4];

    fill_table(&fixture->Hs, table);
    memset(fixture->Offchip, 0xcd, sizeof(fixture->Offchip));
    memset(fixture->Factors, 0xcd, sizeof(fixture->Factors));
    Gcn2SemInit(&vm, fixture->Hs.Code, fixture->Hs.CodeDwords, wave_mask(lanes));
    memcpy(vm.Lds, fixture->Lds, sizeof(vm.Lds));
    if (map_common(&vm, table, sizeof(table)) ||
        Gcn2SemMapMemory(&vm, OFFCHIP_BASE, fixture->Offchip, sizeof(fixture->Offchip), 1) ||
        Gcn2SemMapMemory(&vm, FACTOR_BASE, fixture->Factors, sizeof(fixture->Factors), 1))
        return -1;
    buffer_descriptor(descriptor, OFFCHIP_BASE, 0u, sizeof(fixture->Offchip));
    Gcn2SemSetSgprs(&vm, 6u, descriptor, 4u);
    buffer_descriptor(descriptor, FACTOR_BASE, 0u, sizeof(fixture->Factors));
    Gcn2SemSetSgprs(&vm, 10u, descriptor, 4u);
    vm.Sgprs[14] = pipeline->Patches;
    vm.Sgprs[15] = 0xdeadu;
    vm.Sgprs[16] = OFFCHIP_GROUP_OFFSET;
    vm.Sgprs[17] = FACTOR_GROUP_OFFSET;
    for (lane = 0u; lane < lanes; ++lane)
    {
        const uint32_t patch = lane / pipeline->OutputPoints;

        Gcn2SemSetLaneVgpr(&vm, 0u, lane, FIRST_PRIMITIVE + patch);
        /* The fields next to the IDs are not defined to be zero. */
        Gcn2SemSetLaneVgpr(&vm, 1u, lane, patch | ((lane % pipeline->OutputPoints) << 8) | 0xffffe000u);
    }
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: HS %s\n", pipeline->Name, Gcn2SemError(&vm));
        return -1;
    }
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
    }
    return compare_ring(pipeline->Name, "off-chip", fixture->Offchip, expected, ARRAY_SIZE(expected)) ||
           compare_ring(pipeline->Name, "factor", fixture->Factors, factors, ARRAY_SIZE(factors));
}

/* The control-point phase of an FXC shader, without the fork and join phases. */
static uint32_t
copy_control_point_phase(const uint32_t *hs, uint32_t length, uint32_t *out)
{
    uint32_t position = 2u;

    while (position < length && (hs[position] & 0x7ffu) != 0x73u && (hs[position] & 0x7ffu) != 0x74u)
        position += (hs[position] >> 24) & 0x7fu;
    memcpy(out, hs, position * sizeof(*out));
    out[1] = position;
    return position;
}

static int
test_pipeline(const PIPELINE *pipeline)
{
    static FIXTURE fixture;
    PS4_GCN_ADVANCED_STAGE_INFO hs, ds;
    PS4_GCN_INPUT_ELEMENT elements[MAX_REGISTERS];
    uint32_t tokens[1024];
    uint32_t i, r, ch, length;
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
    length = copy_control_point_phase(pipeline->Hs, pipeline->HsLength, tokens);
    if (Ps4GcnCompileDxbcLs(pipeline->Vs, pipeline->VsLength, elements, pipeline->Registers,
                            &fixture.Layout.Ls, &fixture.Ls) ||
        Ps4GcnCompileDxbcHs(tokens, length, &fixture.Layout, &fixture.Hs))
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

/* Compile the tri control-point phase after replacing one token sequence. */
static int
rejects_edit(const char *what, const uint32_t *find, const uint32_t *replace, uint32_t count)
{
    PS4_GCN_ADVANCED_STAGE_INFO hs, ds;
    PS4_GCN_TESS_LAYOUT layout;
    PS4_GCN_PROGRAM program = {0};
    uint32_t edited[ARRAY_SIZE(pipe_tri_hs_shex)], tokens[ARRAY_SIZE(edited)];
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
    length = copy_control_point_phase(edited, length, tokens);
    if (!rejected)
        rejected = Ps4GcnCompileDxbcHs(tokens, length, &layout, &program) != 0 && !program.Code &&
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
    static const uint32_t points[] = {0x01001894u}, fewer_points[] = {0x01001094u};
    PS4_GCN_ADVANCED_STAGE_INFO hs, ds;
    PS4_GCN_TESS_LAYOUT layout, bad;
    PS4_GCN_PROGRAM program;
    uint32_t tokens[1024], length, i;
    int failures = 0;

    failures += rejects_edit("undeclared input register", input, other_input, 4u);
    failures += rejects_edit("output that the DS reads but the HS does not write", output, other_output, 3u);
    failures += rejects_edit("fork instance ID in the control-point phase", point_id, fork_id, 2u);
    failures += rejects_edit("control-point count of the DS", points, fewer_points, 1u);

    length = copy_control_point_phase(pipe_tri_hs_shex, ARRAY_SIZE(pipe_tri_hs_shex), tokens);
    if (Ps4GcnReadAdvancedStageInfo(pipe_tri_hs_shex, ARRAY_SIZE(pipe_tri_hs_shex), &hs) ||
        Ps4GcnReadAdvancedStageInfo(pipe_tri_ds_shex, ARRAY_SIZE(pipe_tri_ds_shex), &ds) ||
        Ps4GcnPlanTessLayout(&hs, &ds, &layout))
        return failures - 1;
    for (i = 0u; i < 5u; ++i)
    {
        bad = layout;
        switch (i)
        {
            case 0u: ++bad.InputControlPoints; break;
            case 1u: --bad.OutputControlPoints; break;
            case 2u: bad.PointMask[1] = 15u; break; /* o1.zw does not exist. */
            case 3u: bad.PointSlot[2] = 0u; break;
            default: bad.Ls.VertexBytes += 16u; break;
        }
        if (!Ps4GcnCompileDxbcHs(tokens, length, &bad, &program) || program.Code)
        {
            fprintf(stderr, "FAIL [inconsistent layout %u]: accepted\n", i);
            Ps4GcnFreeProgram(&program);
            --failures;
        }
    }
    if (!Ps4GcnCompileDxbcHs(pipe_tri_hs_shex, ARRAY_SIZE(pipe_tri_hs_shex), &layout, &program) || program.Code)
    {
        fprintf(stderr, "FAIL [fork phases]: accepted\n");
        Ps4GcnFreeProgram(&program);
        --failures;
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
    failures += test_rejection() != 0;
    if (failures)
    {
        fprintf(stderr, "=== %d tessellation test failure(s) ===\n", failures);
        return 1;
    }
    puts("=== Tessellation suite: LS and HS matched the CPU model ===");
    return 0;
}
