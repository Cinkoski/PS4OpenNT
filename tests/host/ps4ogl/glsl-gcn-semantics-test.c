/*
 * PROJECT:     PS4 OpenNT host tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     End-to-end GLSL -> GFX7/Liverpool semantic verification
 */

#include "glsl_gcn.h"
#include "../ps4d3d11/gcn2-semantic-vm.h"

#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ACTIVE_LANES 8u
#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "line %d: %s\n", __LINE__, #condition);           \
            goto fail;                                                         \
        }                                                                      \
    } while (0)

static float
bits_f32(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static uint32_t
f32_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static int
check_float(const char *name, uint32_t actual, float expected,
            uint32_t lane, const char *value_name)
{
    float error = fabsf(bits_f32(actual) - expected);
    if (error > 1.0e-5f)
    {
        fprintf(stderr,
                "FAIL [%s]: lane %u %s = %g, expected %g (bits 0x%08"
                PRIx32 ")\n",
                name, lane, value_name, bits_f32(actual), expected, actual);
        return -1;
    }
    return 0;
}

/*
 * Initializer temporaries must be released: with one vec4 local per statement
 * the 256 VGPR budget is only enough if each statement keeps four registers.
 */
static int
check_initialized_locals(const char *vs)
{
    char ps[4096];
    GLSL_GCN_LINK_INPUT input = {0};
    GLSL_GCN_PROGRAM_OUT output = {0};
    size_t used;
    int i, linked;

    used = (size_t)snprintf(ps, sizeof(ps),
                            "#version 330 core\n"
                            "in vec4 vColor;\n"
                            "in vec4 vMath;\n"
                            "out vec4 FragColor;\n"
                            "void main() {\n"
                            "  vec4 a0 = vColor + vMath;\n");
    for (i = 1; i < 40; ++i)
        used += (size_t)snprintf(ps + used, sizeof(ps) - used,
                                 "  vec4 a%d = a%d + vColor * 2.0;\n",
                                 i, i - 1);
    snprintf(ps + used, sizeof(ps) - used, "  FragColor = a39;\n}\n");

    input.VsSource = vs;
    input.FsSource = ps;
    linked = GlslGcnLinkProgram(&input, &output);
    if (!linked)
        fprintf(stderr, "FAIL [GLSL initialized locals]: %s\n", output.ErrorLog);
    GlslGcnFreeProgram(&output);
    return linked ? 0 : -1;
}

int
main(void)
{
    const char *vs =
        "#version 330 core\n"
        "out vec4 vColor;\n"
        "out vec4 vMath;\n"
        "void main() {\n"
        "  float id = float(gl_VertexID);\n"
        "  float instance = float(gl_InstanceID);\n"
        "  int exponent;\n"
        "  float mantissa = frexp(id + 1.5, exponent);\n"
        "  float reconstructed = ldexp(mantissa, exponent);\n"
        "  gl_Position = vec4(id + 1.0, id * 2.0, instance, 1.0);\n"
        "  vColor = vec4(id + 4.0, id + 5.0, id + 6.0, id + 7.0);\n"
        "  vMath = vec4(reconstructed, mantissa, float(exponent), id);\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in vec4 vColor;\n"
        "in vec4 vMath;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "  FragColor = vColor * 2.0 + vMath + vec4(1.0, 2.0, 3.0, 4.0);\n"
        "}\n";
    GLSL_GCN_LINK_INPUT input = {0};
    GLSL_GCN_PROGRAM_OUT output = {0};
    GCN2_SEM_VM vertex_vm, pixel_vm;
    uint64_t active = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    uint32_t lane, component;
    int result = 1;

    if (check_initialized_locals(vs))
        return 1;

    input.VsSource = vs;
    input.FsSource = ps;
    if (!GlslGcnLinkProgram(&input, &output))
    {
        fprintf(stderr, "FAIL [GLSL link]: %s\n", output.ErrorLog);
        return 1;
    }

    Gcn2SemInit(&vertex_vm, output.Vs.Code, output.Vs.CodeDwords, active);
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        Gcn2SemSetLaneVgpr(&vertex_vm, 0u, lane, lane);
        Gcn2SemSetLaneVgpr(&vertex_vm, 3u, lane, lane / 2u);
    }
    if (Gcn2SemRun(&vertex_vm))
    {
        fprintf(stderr, "FAIL [GLSL VS execution]: %s\n",
                Gcn2SemError(&vertex_vm));
        goto fail;
    }
    CHECK(output.Vs.ParamCount == 2u);
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        CHECK(!check_float("GLSL VS", vertex_vm.Exports[12][lane][0],
                           (float)lane + 1.0f, lane, "position.x"));
        CHECK(!check_float("GLSL VS", vertex_vm.Exports[12][lane][1],
                           (float)lane * 2.0f, lane, "position.y"));
        CHECK(!check_float("GLSL VS", vertex_vm.Exports[12][lane][2],
                           (float)(lane / 2u), lane, "position.z"));
        CHECK(!check_float("GLSL VS", vertex_vm.Exports[12][lane][3],
                           1.0f, lane, "position.w"));
        CHECK(!check_float("GLSL VS", vertex_vm.Exports[32][lane][0],
                           (float)lane + 4.0f, lane, "vColor.x"));
    }

    Gcn2SemInit(&pixel_vm, output.Ps.Code, output.Ps.CodeDwords, active);
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        for (component = 0; component < 4u; ++component)
        {
            uint32_t value =
                f32_bits((float)lane + (float)(component + 4u));
            Gcn2SemSetInterpPlane(&pixel_vm, 0u, component, 0u, lane, value);
            Gcn2SemSetInterpPlane(&pixel_vm, 0u, component, 1u, lane, value);
            Gcn2SemSetInterpPlane(&pixel_vm, 0u, component, 2u, lane, value);
        }
        for (component = 0; component < 4u; ++component)
        {
            int exponent = 0;
            float input = (float)lane + 1.5f;
            float mantissa = frexpf(input, &exponent);
            float values[4] = {ldexpf(mantissa, exponent), mantissa,
                               (float)exponent, (float)lane};
            uint32_t value = f32_bits(values[component]);
            Gcn2SemSetInterpPlane(&pixel_vm, 1u, component, 0u, lane, value);
            Gcn2SemSetInterpPlane(&pixel_vm, 1u, component, 1u, lane, value);
            Gcn2SemSetInterpPlane(&pixel_vm, 1u, component, 2u, lane, value);
        }
    }
    if (Gcn2SemRun(&pixel_vm))
    {
        fprintf(stderr, "FAIL [GLSL PS execution]: %s\n",
                Gcn2SemError(&pixel_vm));
        goto fail;
    }
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
        for (component = 0; component < 4u; ++component)
        {
            float expected =
                ((float)lane + (float)(component + 4u)) * 2.0f +
                (float)(component + 1u);
            int exponent = 0;
            float input = (float)lane + 1.5f;
            float mantissa = frexpf(input, &exponent);
            float math[4] = {ldexpf(mantissa, exponent), mantissa,
                             (float)exponent, (float)lane};
            expected += math[component];
            CHECK(!check_float("GLSL PS", pixel_vm.Exports[0][lane][component],
                               expected, lane, "FragColor"));
        }

    CHECK(vertex_vm.InstructionCounts[5][0x3fu] != 0u);
    CHECK(vertex_vm.InstructionCounts[5][0x40u] != 0u);
    CHECK(vertex_vm.InstructionCounts[6][0x2bu] != 0u);
    result = 0;
    puts("PASS [GLSL GCN2 semantics]: VS/PS wave64 results matched reference");

fail:
    GlslGcnFreeProgram(&output);
    return result;
}
