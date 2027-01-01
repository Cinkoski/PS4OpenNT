/*
 * PROJECT:     PS4 OpenNT host tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     End-to-end DXBC -> GFX7/Liverpool semantic verification
 */

#include "dxbc_gcn.h"
#include "gcn2-program-vm.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The miniport probe header uses NT types. */
#define FIELD_OFFSET(type, member) offsetof(type, member)
#define TRUE true
#define FALSE false
#define VOID void
typedef bool BOOLEAN;
typedef int32_t LONG;
typedef uint8_t UCHAR;
typedef uint32_t ULONG, UINT, *PULONG;
typedef uint64_t ULONGLONG;
#include <ps4/ps4_wddm_3d.h>
#include "ps4_gfx7_geometry_gs_probe.h"
#include "ps4_gfx7_so_slots_probe.h"
#include "ps4_gfx7_gs_so_probe.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define ACTIVE_LANES  8u
#define CHECK(test, condition)                                                \
    do {                                                                      \
        if (!(condition)) {                                                   \
            fprintf(stderr, "FAIL [%s] line %d: %s\n", test, __LINE__,        \
                    #condition);                                              \
            return -1;                                                        \
        }                                                                     \
    } while (0)

typedef struct _SM4_BUF
{
    uint32_t Data[8192];
    uint32_t Len;
} SM4_BUF;

static const uint32_t g_PositionOutput[4] = {
    0x00000000u, 0x00000000u, 0x00000000u, 0x3f800000u
};

static void
sm4_push(SM4_BUF *builder, uint32_t value)
{
    if (builder->Len >= ARRAY_SIZE(builder->Data))
    {
        fprintf(stderr, "synthetic DXBC builder overflow\n");
        exit(2);
    }
    builder->Data[builder->Len++] = value;
}

static void
sm4_init(SM4_BUF *builder, uint32_t stage)
{
    builder->Len = 0;
    sm4_push(builder, (stage << 16) | 0x50u);
    sm4_push(builder, 0u);
}

static uint32_t
sm4_begin(SM4_BUF *builder, uint32_t opcode)
{
    uint32_t offset = builder->Len;
    sm4_push(builder, opcode);
    return offset;
}

static void
sm4_end(SM4_BUF *builder, uint32_t offset)
{
    uint32_t length = builder->Len - offset;
    builder->Data[offset] =
        (builder->Data[offset] & 0x80ffffffu) | ((length & 0x7fu) << 24);
}

static uint32_t
sm4_token(uint32_t opcode, int saturated, int nonzero)
{
    return (opcode & 0x7ffu) | (saturated ? (4u << 11) : 0u) |
           (nonzero ? (1u << 18) : 0u);
}

static uint32_t
sm4_swizzle(uint32_t x, uint32_t y, uint32_t z, uint32_t w)
{
    return x | (y << 2) | (z << 4) | (w << 6);
}

static void
sm4_finish(SM4_BUF *builder)
{
    builder->Data[1] = builder->Len;
}

static void
sm4_destination(SM4_BUF *builder, uint32_t type, uint32_t index,
                uint32_t mask)
{
    if (type == 0x0du)
    {
        sm4_push(builder, type << 12);
        return;
    }
    sm4_push(builder, 2u | ((mask & 15u) << 4) | (type << 12) |
                      (1u << 20));
    sm4_push(builder, index);
}

static void
sm4_source(SM4_BUF *builder, uint32_t type, uint32_t index,
           uint32_t swizzle)
{
    sm4_push(builder, 2u | (1u << 2) | ((swizzle & 0xffu) << 4) |
                      (type << 12) | (1u << 20));
    sm4_push(builder, index);
}

static void
sm4_source_scalar(SM4_BUF *builder, uint32_t type, uint32_t index,
                  uint32_t component)
{
    sm4_push(builder, 2u | (2u << 2) | ((component & 3u) << 4) |
                      (type << 12) | (1u << 20));
    sm4_push(builder, index);
}

static void
sm4_immediate_scalar(SM4_BUF *builder, uint32_t value)
{
    sm4_push(builder, 1u | (4u << 12));
    sm4_push(builder, value);
}

static void
sm4_immediate4(SM4_BUF *builder, uint32_t x, uint32_t y,
               uint32_t z, uint32_t w)
{
    sm4_push(builder, 2u | (4u << 12));
    sm4_push(builder, x);
    sm4_push(builder, y);
    sm4_push(builder, z);
    sm4_push(builder, w);
}

static void
sm4_constant_buffer(SM4_BUF *builder, uint32_t slot,
                    uint32_t vector, uint32_t swizzle)
{
    sm4_push(builder, 2u | (1u << 2) | ((swizzle & 0xffu) << 4) |
                      (8u << 12) | (2u << 20));
    sm4_push(builder, slot);
    sm4_push(builder, vector);
}

static void
sm5_system_declaration(SM4_BUF *builder, uint32_t type, uint32_t mask)
{
    sm4_push(builder, 2u | ((mask & 0xfu) << 4) | (type << 12));
}

static void
sm5_system_source(SM4_BUF *builder, uint32_t type, uint32_t swizzle)
{
    sm4_push(builder, 2u | (1u << 2) | ((swizzle & 0xffu) << 4) |
                      (type << 12));
}

static void
sm5_system_source_scalar(SM4_BUF *builder, uint32_t type,
                         uint32_t component)
{
    sm4_push(builder, 2u | (2u << 2) | ((component & 3u) << 4) |
                      (type << 12));
}

static void
sm5_resource_operand(SM4_BUF *builder, uint32_t type, uint32_t slot,
                     uint32_t selection, int destination)
{
    sm4_push(builder, 2u | (destination ? 0u : (1u << 2)) |
                      (selection << 4) | (type << 12) | (1u << 20));
    sm4_push(builder, slot);
}

static void
sm4_instruction0(SM4_BUF *builder, uint32_t opcode)
{
    uint32_t start = sm4_begin(builder, opcode);
    sm4_end(builder, start);
}

static void
sm4_destination_declaration(SM4_BUF *builder, uint32_t opcode,
                             uint32_t index, uint32_t mask,
                             int system_value, uint32_t value)
{
    uint32_t start = sm4_begin(builder, opcode);
    uint32_t type = opcode == 0x60u || opcode == 0x61u ||
                    opcode == 0x62u || opcode == 0x63u ||
                    opcode == 0x64u ? 1u : 2u;
    sm4_destination(builder, type, index, mask);
    if (!system_value)
        sm4_end(builder, start);
    else
    {
        sm4_push(builder, value);
        sm4_end(builder, start);
    }
}

static void
sm4_decl_outputs(SM4_BUF *builder, uint32_t count)
{
    uint32_t i;
    sm4_destination_declaration(builder, 0x67u, 0u, 15u, 1, PS4_SV_POSITION);
    for (i = 1u; i < count; ++i)
    {
        uint32_t start = sm4_begin(builder, 0x65u);
        sm4_destination(builder, 2u, i, 15u);
        sm4_end(builder, start);
    }
}

static void
sm4_decl_temps(SM4_BUF *builder, uint32_t count)
{
    uint32_t start = sm4_begin(builder, 0x68u);
    sm4_push(builder, count);
    sm4_end(builder, start);
}

static void
sm4_mov(SM4_BUF *builder, uint32_t destination_type,
        uint32_t destination_index, uint32_t mask,
        uint32_t source_type, uint32_t source_index, uint32_t swizzle)
{
    uint32_t start = sm4_begin(builder, 0x36u);
    sm4_destination(builder, destination_type, destination_index, mask);
    sm4_source(builder, source_type, source_index, swizzle);
    sm4_end(builder, start);
}

static uint32_t
f32_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static float
bits_f32(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void
sm4_binary(SM4_BUF *builder, uint32_t opcode,
           uint32_t destination_type, uint32_t destination_index,
           uint32_t mask, uint32_t left_type, uint32_t left_index,
           uint32_t left_swizzle, uint32_t right_type,
           uint32_t right_index, uint32_t right_swizzle)
{
    uint32_t start = sm4_begin(builder, opcode);
    sm4_destination(builder, destination_type, destination_index, mask);
    sm4_source(builder, left_type, left_index, left_swizzle);
    sm4_source(builder, right_type, right_index, right_swizzle);
    sm4_end(builder, start);
}

static void
sm4_binary_imm(SM4_BUF *builder, uint32_t opcode,
               uint32_t destination_type, uint32_t destination_index,
               uint32_t mask, uint32_t source_type,
               uint32_t source_index, uint32_t source_swizzle,
               uint32_t immediate)
{
    uint32_t start = sm4_begin(builder, opcode);
    sm4_destination(builder, destination_type, destination_index, mask);
    sm4_source(builder, source_type, source_index, source_swizzle);
    sm4_immediate_scalar(builder, immediate);
    sm4_end(builder, start);
}

static void
sm4_unary(SM4_BUF *builder, uint32_t opcode,
          uint32_t destination_type, uint32_t destination_index,
          uint32_t mask, uint32_t source_type,
          uint32_t source_index, uint32_t swizzle)
{
    uint32_t start = sm4_begin(builder, opcode);
    sm4_destination(builder, destination_type, destination_index, mask);
    sm4_source(builder, source_type, source_index, swizzle);
    sm4_end(builder, start);
}

static uint32_t
export_target(const PS4_GCN_PROGRAM *program, uint32_t output)
{
    uint32_t param;

    if (output == 0u)
        return 12u;
    for (param = 0u; param < program->ParamCount; ++param)
        if (program->ParamRegMap[param] == (uint8_t)output)
            return 32u + param;
    return UINT32_MAX;
}

static int
compile_and_run(const char *name, const SM4_BUF *builder, uint64_t lane_mask,
                PS4_GCN_PROGRAM *program, GCN2_SEM_VM *vm)
{
    uint32_t lane;

    CHECK(name, !Ps4GcnCompileDxbc(builder->Data, builder->Len,
                                  NULL, 0u, NULL, 0u, NULL, 0u, 0u,
                                  program));
    init_program_vm(vm, program, lane_mask);
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
        if (lane_mask & (UINT64_C(1) << lane))
        {
            Gcn2SemSetLaneVgpr(vm, 0u, lane, lane);
            Gcn2SemSetLaneVgpr(vm, 1u, lane, lane + 64u);
            Gcn2SemSetLaneVgpr(vm, 2u, lane, lane + 128u);
            Gcn2SemSetLaneVgpr(vm, 3u, lane, lane + 192u);
        }
    if (Gcn2SemRun(vm))
    {
        fprintf(stderr, "FAIL [%s]: GCN2 semantic VM: %s\n",
                name, Gcn2SemError(vm));
        return -1;
    }
    return 0;
}

static int
check_export_u32(const char *name, const GCN2_SEM_VM *vm,
                 const PS4_GCN_PROGRAM *program, uint32_t output,
                 uint32_t component, uint32_t lane, uint32_t expected)
{
    uint32_t target = export_target(program, output);
    if (target == UINT32_MAX ||
        vm->Exports[target][lane][component] != expected)
    {
        fprintf(stderr,
                "FAIL [%s]: o%u.%c lane %u = 0x%08" PRIx32
                ", expected 0x%08" PRIx32 " (target=%u)\n",
                name, output, "xyzw"[component], lane,
                target == UINT32_MAX ? 0u
                                     : vm->Exports[target][lane][component],
                expected, target);
        return -1;
    }
    return 0;
}

static uint32_t
popcount_u32(uint32_t value)
{
    uint32_t count = 0;
    while (value)
    {
        value &= value - 1u;
        ++count;
    }
    return count;
}

static uint32_t
reverse_u32(uint32_t value)
{
    uint32_t result = 0;
    uint32_t bit;
    for (bit = 0; bit < 32u; ++bit)
        result |= ((value >> (31u - bit)) & 1u) << bit;
    return result;
}

static int
test_integer_alu(void)
{
    const char *name = "DXBC integer ALU and wave divergence";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t start, lane;
    int result = -1;

    sm4_init(&builder, 1u);
    sm4_destination_declaration(&builder, 0x60u, 0u, 1u, 1, PS4_SV_VERTEX_ID);
    sm4_decl_outputs(&builder, 10u);
    sm4_decl_temps(&builder, 8u);
    sm4_mov(&builder, 0u, 0u, 15u, 1u, 0u, 0x00u);

    sm4_binary_imm(&builder, 0x1eu, 2u, 1u, 1u, 1u, 0u,
                   sm4_swizzle(0, 0, 0, 0), 7u);
    sm4_binary_imm(&builder, 0x24u, 2u, 1u, 2u, 1u, 0u,
                   sm4_swizzle(0, 0, 0, 0), UINT32_MAX - 2u);
    sm4_binary_imm(&builder, 0x25u, 2u, 1u, 4u, 1u, 0u,
                   sm4_swizzle(0, 0, 0, 0), UINT32_MAX - 2u);
    start = sm4_begin(&builder, 0x23u);
    sm4_destination(&builder, 2u, 1u, 8u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_immediate_scalar(&builder, 3u);
    sm4_immediate_scalar(&builder, 5u);
    sm4_end(&builder, start);

    sm4_binary_imm(&builder, 0x29u, 2u, 2u, 1u, 1u, 0u,
                   sm4_swizzle(0, 0, 0, 0), 3u);
    sm4_binary_imm(&builder, 0x2au, 2u, 2u, 2u, 1u, 0u,
                   sm4_swizzle(0, 0, 0, 0), 1u);
    sm4_binary_imm(&builder, 0x55u, 2u, 2u, 4u, 1u, 0u,
                   sm4_swizzle(0, 0, 0, 0), 1u);
    start = sm4_begin(&builder, 0x28u);
    sm4_destination(&builder, 2u, 2u, 8u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_end(&builder, start);

    sm4_binary_imm(&builder, 0x01u, 2u, 3u, 1u, 1u, 0u,
                   sm4_swizzle(0, 0, 0, 0), 5u);
    sm4_binary_imm(&builder, 0x3cu, 2u, 3u, 2u, 1u, 0u,
                   sm4_swizzle(0, 0, 0, 0), 8u);
    sm4_binary_imm(&builder, 0x57u, 2u, 3u, 4u, 1u, 0u,
                   sm4_swizzle(0, 0, 0, 0), 0xaau);
    start = sm4_begin(&builder, 0x3bu);
    sm4_destination(&builder, 2u, 3u, 8u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_end(&builder, start);

    start = sm4_begin(&builder, 0x86u);
    sm4_destination(&builder, 2u, 4u, 1u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x87u);
    sm4_destination(&builder, 2u, 4u, 2u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x88u);
    sm4_destination(&builder, 2u, 4u, 4u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x8du);
    sm4_destination(&builder, 2u, 4u, 8u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_end(&builder, start);

    start = sm4_begin(&builder, 0x84u);
    sm4_destination(&builder, 2u, 5u, 1u);
    sm4_destination(&builder, 2u, 5u, 2u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_immediate_scalar(&builder, UINT32_MAX);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x26u);
    sm4_destination(&builder, 2u, 5u, 4u);
    sm4_destination(&builder, 2u, 5u, 8u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_immediate_scalar(&builder, UINT32_MAX - 2u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x8au);
    sm4_destination(&builder, 2u, 8u, 1u);
    sm4_immediate_scalar(&builder, 8u);
    sm4_immediate_scalar(&builder, 4u);
    sm4_immediate_scalar(&builder, 0xa5a55a5au);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x8bu);
    sm4_destination(&builder, 2u, 8u, 2u);
    sm4_immediate_scalar(&builder, 8u);
    sm4_immediate_scalar(&builder, 0u);
    sm4_immediate_scalar(&builder, 0x000000a5u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x8cu);
    sm4_destination(&builder, 2u, 8u, 4u);
    sm4_immediate_scalar(&builder, 8u);
    sm4_immediate_scalar(&builder, 0u);
    sm4_immediate_scalar(&builder, 0x12345678u);
    sm4_immediate_scalar(&builder, 0xdeadbeefu);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xd5u);
    sm4_destination(&builder, 2u, 8u, 8u);
    sm4_immediate_scalar(&builder, 0x01020304u);
    sm4_immediate_scalar(&builder, 0x04030201u);
    sm4_immediate_scalar(&builder, 5u);
    sm4_end(&builder, start);
    sm4_binary_imm(&builder, 0x1eu, 0u, 2u, 1u, 1u, 0u, 0u, 7u);
    start = sm4_begin(&builder, 0x4eu);
    sm4_destination(&builder, 2u, 7u, 1u);
    sm4_destination(&builder, 2u, 7u, 2u);
    sm4_source_scalar(&builder, 0u, 2u, 0u);
    sm4_immediate_scalar(&builder, 3u);
    sm4_end(&builder, start);

    start = sm4_begin(&builder, sm4_token(0x22u, 0, 0));
    sm4_destination(&builder, 0u, 1u, 15u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_immediate_scalar(&builder, 4u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, sm4_token(0x1fu, 0, 1));
    sm4_source_scalar(&builder, 0u, 1u, 0u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x36u);
    sm4_destination(&builder, 2u, 6u, 15u);
    sm4_immediate_scalar(&builder, 0x11111111u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x12u);
    start = sm4_begin(&builder, 0x36u);
    sm4_destination(&builder, 2u, 6u, 15u);
    sm4_immediate_scalar(&builder, 0x22222222u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x15u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    if (compile_and_run(name, &builder, lanes, &program, &vm))
        goto done;
    CHECK(name, program.ParamCount == 9u);
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        uint64_t product = (uint64_t)(int64_t)(int32_t)lane *
                           (int64_t)(int32_t)(UINT32_MAX - 2u);
        uint32_t high = (uint32_t)(product >> 32);
        uint32_t low = (uint32_t)product;
        uint64_t sum = (uint64_t)lane + UINT32_MAX;
        if (check_export_u32(name, &vm, &program, 0u, 0u, lane,
                             g_PositionOutput[0]) ||
            check_export_u32(name, &vm, &program, 1u, 0u, lane, lane + 7u) ||
            check_export_u32(name, &vm, &program, 1u, 1u, lane,
                             lane) ||
            check_export_u32(name, &vm, &program, 1u, 2u, lane,
                             UINT32_MAX - 2u) ||
            check_export_u32(name, &vm, &program, 1u, 3u, lane,
                             (uint32_t)(lane * 3u + 5u)) ||
            check_export_u32(name, &vm, &program, 2u, 0u, lane, lane << 3) ||
            check_export_u32(name, &vm, &program, 2u, 1u, lane, lane >> 1) ||
            check_export_u32(name, &vm, &program, 2u, 2u, lane,
                             lane >> 1) ||
            check_export_u32(name, &vm, &program, 2u, 3u, lane,
                             (uint32_t)-(int32_t)lane) ||
            check_export_u32(name, &vm, &program, 3u, 0u, lane, lane & 5u) ||
            check_export_u32(name, &vm, &program, 3u, 1u, lane, lane | 8u) ||
            check_export_u32(name, &vm, &program, 3u, 2u, lane,
                             lane ^ 0xaau) ||
            check_export_u32(name, &vm, &program, 3u, 3u, lane, ~lane) ||
            check_export_u32(name, &vm, &program, 4u, 0u, lane,
                             popcount_u32(lane)) ||
            check_export_u32(name, &vm, &program, 4u, 1u, lane,
                             lane ? 31u - __builtin_clz(lane) : UINT32_MAX) ||
            check_export_u32(name, &vm, &program, 4u, 2u, lane,
                             lane ? __builtin_ctz(lane) : UINT32_MAX) ||
            check_export_u32(name, &vm, &program, 4u, 3u, lane,
                             reverse_u32(lane)) ||
            check_export_u32(name, &vm, &program, 5u, 0u, lane,
                             (uint32_t)sum) ||
            check_export_u32(name, &vm, &program, 5u, 1u, lane,
                             sum > UINT32_MAX) ||
            check_export_u32(name, &vm, &program, 5u, 2u, lane, high) ||
            check_export_u32(name, &vm, &program, 5u, 3u, lane, low) ||
            check_export_u32(name, &vm, &program, 6u, 0u, lane,
                             lane < 4u ? 0x11111111u : 0x22222222u) ||
            check_export_u32(name, &vm, &program, 7u, 0u, lane,
                             (lane + 7u) / 3u) ||
            check_export_u32(name, &vm, &program, 7u, 1u, lane,
                             (lane + 7u) % 3u) ||
            check_export_u32(name, &vm, &program, 8u, 0u, lane, 0xa5u) ||
            check_export_u32(name, &vm, &program, 8u, 1u, lane,
                             UINT32_C(0xffffffa5)) ||
            check_export_u32(name, &vm, &program, 8u, 2u, lane,
                             0xdeadbe78u) ||
            check_export_u32(name, &vm, &program, 8u, 3u, lane, 13u))
            goto done;
    }
    CHECK(name, vm.InstructionCounts[7][0x23u] == 0u);
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

static int
check_float_bits(const char *name, uint32_t actual, float expected,
                  float tolerance, uint32_t lane, uint32_t output,
                  uint32_t component)
{
    float a = 0.0f, error;
    memcpy(&a, &actual, sizeof(a));
    error = fabsf(a - expected);
    if (isnan(a) != isnan(expected) || error > tolerance)
    {
        fprintf(stderr,
                "FAIL [%s]: o%u.%c lane %u = %g (0x%08" PRIx32
                "), expected %g +/- %g\n",
                name, output, "xyzw"[component], lane, a, actual,
                expected, tolerance);
        return -1;
    }
    return 0;
}

static int
test_float_control_flow(void)
{
    const char *name = "DXBC float ALU and SIMD control flow";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t start, lane;
    int result = -1;

    sm4_init(&builder, 1u);
    sm4_destination_declaration(&builder, 0x60u, 0u, 1u, 1, PS4_SV_VERTEX_ID);
    sm4_decl_outputs(&builder, 6u);
    sm4_decl_temps(&builder, 4u);

    start = sm4_begin(&builder, 0x2bu);
    sm4_destination(&builder, 0u, 0u, 1u);
    sm4_source_scalar(&builder, 1u, 0u, 0u);
    sm4_end(&builder, start);
    sm4_binary_imm(&builder, 0x00u, 2u, 1u, 1u, 0u, 0u,
                   sm4_swizzle(0, 0, 0, 0), 0x3f000000u);
    sm4_binary_imm(&builder, 0x38u, 2u, 1u, 2u, 0u, 0u,
                   sm4_swizzle(0, 0, 0, 0), 0x40000000u);
    start = sm4_begin(&builder, 0x32u);
    sm4_destination(&builder, 2u, 1u, 4u);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_immediate_scalar(&builder, 0x40000000u);
    sm4_immediate_scalar(&builder, 0x3f800000u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x0eu);
    sm4_destination(&builder, 2u, 1u, 8u);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_immediate_scalar(&builder, 0x40400000u);
    sm4_end(&builder, start);

    sm4_binary_imm(&builder, 0x0fu, 2u, 2u, 1u, 0u, 0u, 0xe4u,
                   0x40000000u);
    sm4_binary_imm(&builder, 0x10u, 2u, 2u, 2u, 0u, 0u, 0xe4u,
                   0x3fc00000u);
    sm4_binary_imm(&builder, 0x11u, 2u, 2u, 4u, 0u, 0u, 0xe4u,
                   0x40800000u);
    for (start = 0u; start < 2u; ++start)
    {
        uint32_t opcode = start ? 0x45u : 0x31u;
        (void)opcode;
    }

    start = sm4_begin(&builder, sm4_token(0x22u, 0, 0));
    sm4_destination(&builder, 0u, 1u, 1u);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_immediate_scalar(&builder, 0x40800000u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, sm4_token(0x1fu, 0, 1));
    sm4_source_scalar(&builder, 0u, 1u, 0u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x36u);
    sm4_destination(&builder, 2u, 3u, 15u);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x12u);
    start = sm4_begin(&builder, 0x36u);
    sm4_destination(&builder, 2u, 3u, 15u);
    sm4_immediate_scalar(&builder, 0xbf800000u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x15u);

    start = sm4_begin(&builder, 0x36u);
    sm4_destination(&builder, 2u, 4u, 15u);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    if (compile_and_run(name, &builder, lanes, &program, &vm))
        goto done;
    CHECK(name, program.ParamCount == 5u);
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        float x = (float)lane;
        uint32_t target3 = export_target(&program, 3u);
        uint32_t target4 = export_target(&program, 4u);
        if (check_float_bits(name, vm.Exports[export_target(&program, 1u)][lane][0],
                             x + 0.5f, 0.0f, lane, 1u, 0u) ||
            check_float_bits(name, vm.Exports[export_target(&program, 1u)][lane][1],
                             x * 2.0f, 0.0f, lane, 1u, 1u) ||
            check_float_bits(name, vm.Exports[export_target(&program, 1u)][lane][2],
                             x * 2.0f + 1.0f, 0.0f, lane, 1u, 2u) ||
            check_float_bits(name, vm.Exports[export_target(&program, 1u)][lane][3],
                             x / 3.0f, 1.0e-6f, lane, 1u, 3u) ||
            check_float_bits(name, vm.Exports[target3][lane][0],
                             lane < 4u ? x : -1.0f, 0.0f, lane, 3u, 0u) ||
            check_float_bits(name, vm.Exports[target4][lane][0], x,
                             0.0f, lane, 4u, 0u))
        {
            goto done;
        }
    }
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

static int
test_float_math_and_conversion(void)
{
    const char *name = "DXBC float math, dot products and conversions";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t start, lane, component;
    int result = -1;

    sm4_init(&builder, 1u);
    sm4_destination_declaration(&builder, 0x60u, 0u, 1u, 1,
                                PS4_SV_VERTEX_ID);
    sm4_decl_outputs(&builder, 9u);
    sm4_decl_temps(&builder, 4u);

    sm4_unary(&builder, 0x2bu, 0u, 0u, 1u, 1u, 0u, 0u);
    sm4_binary_imm(&builder, 0x00u, 0u, 0u, 1u, 0u, 0u, 0u,
                   0x3f800000u);
    sm4_unary(&builder, 0x81u, 2u, 1u, 1u, 0u, 0u, 0u);
    sm4_unary(&builder, 0x44u, 2u, 1u, 2u, 0u, 0u, 0u);
    sm4_unary(&builder, 0x4bu, 2u, 1u, 4u, 0u, 0u, 0u);
    sm4_unary(&builder, 0x19u, 2u, 1u, 8u, 0u, 0u, 0u);
    sm4_unary(&builder, 0x2fu, 2u, 2u, 1u, 0u, 0u, 0u);
    sm4_unary(&builder, 0x1au, 2u, 2u, 2u, 0u, 0u, 0u);
    sm4_unary(&builder, 0x40u, 2u, 2u, 4u, 0u, 0u, 0u);
    sm4_unary(&builder, 0x42u, 2u, 2u, 8u, 0u, 0u, 0u);

    start = sm4_begin(&builder, 0x4du);
    sm4_destination(&builder, 2u, 3u, 1u);
    sm4_destination(&builder, 2u, 3u, 2u);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_end(&builder, start);
    sm4_unary(&builder, 0x82u, 2u, 4u, 1u, 0u, 0u, 0u);
    sm4_unary(&builder, 0x83u, 2u, 4u, 2u, 2u, 4u, 0u);

    start = sm4_begin(&builder, 0x36u);
    sm4_destination(&builder, 0u, 1u, 15u);
    sm4_immediate4(&builder, 0x3f800000u, 0x40000000u,
                   0x40400000u, 0x40800000u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x0fu);
    sm4_destination(&builder, 2u, 5u, 1u);
    sm4_source(&builder, 0u, 1u, sm4_swizzle(0, 1, 0, 0));
    sm4_source(&builder, 0u, 1u, sm4_swizzle(2, 3, 0, 0));
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x10u);
    sm4_destination(&builder, 2u, 5u, 2u);
    sm4_source(&builder, 0u, 1u, sm4_swizzle(0, 1, 2, 0));
    sm4_source(&builder, 0u, 1u, sm4_swizzle(3, 2, 1, 0));
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x11u);
    sm4_destination(&builder, 2u, 5u, 4u);
    sm4_source(&builder, 0u, 1u, 0xe4u);
    sm4_source(&builder, 0u, 1u, sm4_swizzle(3, 2, 1, 0));
    sm4_end(&builder, start);
    sm4_binary_imm(&builder, sm4_token(0x00u, 1, 0), 2u, 6u, 1u,
                   0u, 0u, 0u, 0xbf800000u);

    sm4_binary(&builder, 0x18u, 2u, 7u, 1u,
               0u, 0u, 0u, 0u, 0u, sm4_swizzle(1, 1, 1, 1));
    start = sm4_begin(&builder, 0x37u);
    sm4_destination(&builder, 2u, 7u, 2u);
    sm4_source_scalar(&builder, 2u, 7u, 0u);
    sm4_immediate_scalar(&builder, 0x3f000000u);
    sm4_immediate_scalar(&builder, 0xbf800000u);
    sm4_end(&builder, start);
    for (component = 0; component < 4u; ++component)
    {
        static const uint32_t opcode[4] = {0x18u, 0x39u, 0x31u, 0x1du};
        start = sm4_begin(&builder, opcode[component]);
        sm4_destination(&builder, 2u, 8u, 1u << component);
        sm4_immediate_scalar(&builder, 0x7fc00000u);
        sm4_immediate_scalar(&builder, 0u);
        sm4_end(&builder, start);
    }
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    if (compile_and_run(name, &builder, lanes, &program, &vm))
        goto done;
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        float value = (float)lane + 1.0f;
        uint32_t half;
        uint32_t target1 = export_target(&program, 1u);
        uint32_t target2 = export_target(&program, 2u);
        uint32_t target3 = export_target(&program, 3u);
        uint32_t target4 = export_target(&program, 4u);
        uint32_t target5 = export_target(&program, 5u);
        uint32_t target6 = export_target(&program, 6u);
        uint32_t target7 = export_target(&program, 7u);
        if (check_float_bits(name, vm.Exports[target1][lane][0],
                             1.0f / value, 5.0e-5f, lane, 1u, 0u) ||
            check_float_bits(name, vm.Exports[target1][lane][1],
                             1.0f / sqrtf(value), 5.0e-5f, lane, 1u, 1u) ||
            check_float_bits(name, vm.Exports[target1][lane][2],
                             sqrtf(value), 5.0e-5f, lane, 1u, 2u) ||
            check_float_bits(name, vm.Exports[target1][lane][3],
                             exp2f(value), 5.0e-3f, lane, 1u, 3u) ||
            check_float_bits(name, vm.Exports[target2][lane][0],
                             log2f(value), 5.0e-5f, lane, 2u, 0u) ||
            check_float_bits(name, vm.Exports[target2][lane][1],
                             value - floorf(value), 0.0f, lane, 2u, 1u) ||
            check_float_bits(name, vm.Exports[target2][lane][2],
                             nearbyintf(value), 0.0f, lane, 2u, 2u) ||
            check_float_bits(name, vm.Exports[target2][lane][3],
                             ceilf(value), 0.0f, lane, 2u, 3u) ||
            check_float_bits(name, vm.Exports[target3][lane][0],
                             sinf(value), 2.0e-5f, lane, 3u, 0u) ||
            check_float_bits(name, vm.Exports[target3][lane][1],
                             cosf(value), 2.0e-5f, lane, 3u, 1u) ||
            check_float_bits(name, vm.Exports[target4][lane][1],
                             value, 1.0f, lane, 4u, 1u) ||
            check_float_bits(name, vm.Exports[target5][lane][0],
                             11.0f, 0.0f, lane, 5u, 0u) ||
            check_float_bits(name, vm.Exports[target5][lane][1],
                             16.0f, 0.0f, lane, 5u, 1u) ||
            check_float_bits(name, vm.Exports[target5][lane][2],
                             20.0f, 0.0f, lane, 5u, 2u) ||
            check_float_bits(name, vm.Exports[target6][lane][0],
                             lane ? 1.0f : 0.0f, 0.0f,
                             lane, 6u, 0u) ||
            check_export_u32(name, &vm, &program, 7u, 0u, lane,
                             0u) ||
            check_float_bits(name, vm.Exports[target7][lane][1],
                             -1.0f, 0.0f,
                             lane, 7u, 1u) ||
            check_export_u32(name, &vm, &program, 8u, 0u, lane, 0u) ||
            check_export_u32(name, &vm, &program, 8u, 1u, lane, UINT32_MAX) ||
            check_export_u32(name, &vm, &program, 8u, 2u, lane, 0u) ||
            check_export_u32(name, &vm, &program, 8u, 3u, lane, 0u))
            goto done;
        half = vm.Exports[target4][lane][0];
        CHECK(name, half < 0x10000u);
    }
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

static int
test_sincos_large_angles(void)
{
    const char *name = "DXBC sincos of angles beyond 256 turns";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    static GCN2_SEM_VM vm;
    uint32_t start, lane;
    int result = -1;

    sm4_init(&builder, 1u);
    sm4_destination_declaration(&builder, 0x60u, 0u, 1u, 1, PS4_SV_VERTEX_ID);
    sm4_decl_outputs(&builder, 2u);
    sm4_decl_temps(&builder, 1u);
    /* angle = (float)(SV_VertexID - 4) * 1500 */
    sm4_binary_imm(&builder, 0x1eu, 0u, 0u, 1u, 1u, 0u, 0u, (uint32_t)-4);
    sm4_unary(&builder, 0x2bu, 0u, 0u, 1u, 0u, 0u, 0u);
    sm4_binary_imm(&builder, 0x38u, 0u, 0u, 1u, 0u, 0u, 0u, f32_bits(1500.0f));
    start = sm4_begin(&builder, 0x4du);
    sm4_destination(&builder, 2u, 1u, 1u);
    sm4_destination(&builder, 2u, 1u, 2u);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    if (compile_and_run(name, &builder, lanes, &program, &vm))
        goto done;
    for (lane = 0u; lane < ACTIVE_LANES; ++lane)
    {
        const uint32_t *value = vm.Exports[export_target(&program, 1u)][lane];
        const float angle = ((float)lane - 4.0f) * 1500.0f;

        /* Single precision leaves about 4e-4 radians of error at 6000 radians. */
        if (check_float_bits(name, value[0], sinf(angle), 1.0e-3f, lane, 1u, 0u) ||
            check_float_bits(name, value[1], cosf(angle), 1.0e-3f, lane, 1u, 1u))
            goto done;
    }
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

static int
test_vertex_fetch_and_constant_buffer(void)
{
    const char *name = "DXBC VS vertex fetch and CB0 ABI";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    const uint64_t vb_base = UINT64_C(0x100000);
    const uint64_t cb_base = UINT64_C(0x200000);
    float vertices[ACTIVE_LANES][4];
    float constants[4] = {10.0f, 20.0f, 30.0f, 40.0f};
    uint32_t vb_desc[4] = {(uint32_t)vb_base, 0u, sizeof(vertices), 0u};
    uint32_t cb_desc[4] = {(uint32_t)cb_base, 0u, sizeof(constants), 0u};
    const PS4_GCN_INPUT_ELEMENT input = {
        0u, 0u, 2u, 0u, 0u, 0u
    };
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t start, lane, component;
    int result = -1;

    for (lane = 0; lane < ACTIVE_LANES; ++lane)
        for (component = 0; component < 4u; ++component)
            vertices[lane][component] =
                (float)(100u * lane + component);

    sm4_init(&builder, 1u);
    start = sm4_begin(&builder, 0x59u);
    sm4_constant_buffer(&builder, 0u, 1u, 0xe4u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x5fu);
    sm4_destination(&builder, 1u, 0u, 15u);
    sm4_end(&builder, start);
    sm4_decl_outputs(&builder, 2u);
    sm4_mov(&builder, 2u, 0u, 15u, 1u, 0u, 0xe4u);
    start = sm4_begin(&builder, 0x00u);
    sm4_destination(&builder, 2u, 1u, 15u);
    sm4_source(&builder, 1u, 0u, 0xe4u);
    sm4_constant_buffer(&builder, 0u, 0u, 0xe4u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    CHECK(name, !Ps4GcnCompileDxbc(builder.Data, builder.Len,
                                  NULL, 0u, NULL, 0u, &input, 1u, 0u,
                                  &program));
    init_program_vm(&vm, &program, lanes);
    Gcn2SemSetSgprs(&vm, 2u, cb_desc, 4u);
    Gcn2SemSetSgprs(&vm, 6u, vb_desc, 4u);
    vm.Sgprs[12] = 16u;
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
        Gcn2SemSetLaneVgpr(&vm, 0u, lane, lane);
    CHECK(name, !Gcn2SemMapMemory(&vm, vb_base, vertices,
                                  sizeof(vertices), 0));
    CHECK(name, !Gcn2SemMapMemory(&vm, cb_base, constants,
                                  sizeof(constants), 0));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
        for (component = 0; component < 4u; ++component)
        {
            float vertex = vertices[lane][component];
            if (check_float_bits(
                    name, vm.Exports[12][lane][component],
                    vertex, 0.0f, lane, 0u, component) ||
                check_export_u32(name, &vm, &program, 1u, component,
                                 lane,
                                 f32_bits(vertex + constants[component])))
                goto done;
        }
    CHECK(name, vm.InstructionCounts[9][0x0eu] != 0u);
    CHECK(name, vm.InstructionCounts[3][0x08u] != 0u);
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

/* Feature levels 10_1 and 11_0 allow 32 elements. The last element feeds the first register. */
static int
test_vertex_fetch_32_elements(void)
{
    const char *name = "DXBC VS with 32 input elements";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    const uint64_t vb_base = UINT64_C(0x100000);
    static float vertices[ACTIVE_LANES][PS4_GCN_MAX_INPUT_ELEMENTS][4];
    uint32_t vb_desc[4] = {(uint32_t)vb_base, 0u, sizeof(vertices), 0u};
    PS4_GCN_INPUT_ELEMENT input[PS4_GCN_MAX_INPUT_ELEMENTS] = {{0}};
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t start, lane, element, component;
    int result = -1;

    CHECK(name, PS4_GCN_MAX_INPUT_ELEMENTS == 32);
    for (element = 0; element < PS4_GCN_MAX_INPUT_ELEMENTS; ++element)
    {
        input[element].AlignedByteOffset = element * 16u;
        input[element].DxgiFormat = 2u; /* R32G32B32A32_FLOAT */
        input[element].InputRegister = PS4_GCN_MAX_INPUT_ELEMENTS - 1u - element;
        for (lane = 0; lane < ACTIVE_LANES; ++lane)
            for (component = 0; component < 4u; ++component)
                vertices[lane][element][component] = (float)(1000u * element + 10u * lane + component);
    }

    sm4_init(&builder, 1u);
    for (element = 0; element < PS4_GCN_MAX_INPUT_ELEMENTS; ++element)
    {
        start = sm4_begin(&builder, 0x5fu);
        sm4_destination(&builder, 1u, element, 15u);
        sm4_end(&builder, start);
    }
    sm4_decl_outputs(&builder, 3u);
    start = sm4_begin(&builder, 0x68u);
    sm4_push(&builder, 1u);
    sm4_end(&builder, start);
    sm4_mov(&builder, 0u, 0u, 15u, 1u, 0u, 0xe4u);
    for (element = 1; element < PS4_GCN_MAX_INPUT_ELEMENTS; ++element)
    {
        start = sm4_begin(&builder, 0x00u);
        sm4_destination(&builder, 0u, 0u, 15u);
        sm4_source(&builder, 0u, 0u, 0xe4u);
        sm4_source(&builder, 1u, element, 0xe4u);
        sm4_end(&builder, start);
    }
    sm4_mov(&builder, 2u, 0u, 15u, 0u, 0u, 0xe4u);
    sm4_mov(&builder, 2u, 1u, 15u, 1u, 0u, 0xe4u);
    sm4_mov(&builder, 2u, 2u, 15u, 1u, 31u, 0xe4u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    CHECK(name, !Ps4GcnCompileDxbc(builder.Data, builder.Len, NULL, 0u, NULL, 0u, input,
                                  PS4_GCN_MAX_INPUT_ELEMENTS, 0u, &program));
    init_program_vm(&vm, &program, lanes);
    Gcn2SemSetSgprs(&vm, 6u, vb_desc, 4u);
    vm.Sgprs[12] = sizeof(vertices[0]);
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
        Gcn2SemSetLaneVgpr(&vm, 0u, lane, lane);
    CHECK(name, !Gcn2SemMapMemory(&vm, vb_base, vertices, sizeof(vertices), 0));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
        for (component = 0; component < 4u; ++component)
        {
            float sum = 0.0f;
            for (element = 0; element < PS4_GCN_MAX_INPUT_ELEMENTS; ++element)
                sum += vertices[lane][element][component];
            if (check_float_bits(name, vm.Exports[12][lane][component], sum, 0.0f, lane, 0u, component) ||
                check_export_u32(name, &vm, &program, 1u, component, lane,
                                 f32_bits(vertices[lane][31][component])) ||
                check_export_u32(name, &vm, &program, 2u, component, lane,
                                 f32_bits(vertices[lane][0][component])))
                goto done;
        }
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

static int
test_compute_memory_and_atomics(void)
{
    const char *name = "DXBC CS memory, LDS and atomics";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    const uint64_t memory_base = UINT64_C(0x1000000);
    const uint64_t table_base = UINT64_C(0x2000000);
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t memory[128] = {0};
    uint32_t table[0x200] = {0};
    uint32_t descriptor[4] = {0};
    uint32_t start, lane;
    int result = -1;

    for (lane = 0; lane < ACTIVE_LANES; ++lane)
        memory[lane] = 0x100u + lane;
    memory[32] = 0x33u;

    sm4_init(&builder, 5u);
    start = sm4_begin(&builder, 0x9bu);
    sm4_push(&builder, ACTIVE_LANES);
    sm4_push(&builder, 1u);
    sm4_push(&builder, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x9du);
    sm5_resource_operand(&builder, 0x1eu, 0u, 0u, 1);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x9du);
    sm5_resource_operand(&builder, 0x1eu, 1u, 0u, 1);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x9fu);
    sm5_resource_operand(&builder, 0x1fu, 0u, 0u, 1);
    sm4_push(&builder, 256u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x5fu);
    sm5_system_declaration(&builder, 0x22u, 7u);
    sm4_end(&builder, start);
    sm4_decl_temps(&builder, 5u);

    start = sm4_begin(&builder, 0x29u);
    sm4_destination(&builder, 0u, 0u, 1u);
    sm5_system_source_scalar(&builder, 0x22u, 0u);
    sm4_immediate_scalar(&builder, 2u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xa5u);
    sm4_destination(&builder, 0u, 1u, 15u);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm5_resource_operand(&builder, 0x1eu, 1u, 0xe4u, 0);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xa6u);
    sm5_resource_operand(&builder, 0x1fu, 0u, 1u, 1);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_source_scalar(&builder, 0u, 1u, 0u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0xbeu | (3u << 11));

    start = sm4_begin(&builder, 0xb4u);
    sm4_destination(&builder, 0u, 2u, 1u);
    sm5_resource_operand(&builder, 0x1fu, 0u, 1u, 1);
    sm4_immediate_scalar(&builder, 0u);
    sm4_immediate_scalar(&builder, 1u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0xbeu | (3u << 11));
    start = sm4_begin(&builder, 0xadu);
    sm5_resource_operand(&builder, 0x1eu, 0u, 1u, 1);
    sm4_immediate_scalar(&builder, 128u);
    sm4_immediate_scalar(&builder, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x1eu);
    sm4_destination(&builder, 0u, 1u, 1u);
    sm4_source_scalar(&builder, 0u, 1u, 0u);
    sm5_system_source_scalar(&builder, 0x22u, 0u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xa6u);
    sm5_resource_operand(&builder, 0x1eu, 0u, 1u, 1);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_source_scalar(&builder, 0u, 1u, 0u);
    sm4_end(&builder, start);

    start = sm4_begin(&builder, 0xa5u);
    sm4_destination(&builder, 0u, 3u, 1u);
    sm4_immediate_scalar(&builder, 0u);
    sm5_resource_operand(&builder, 0x1fu, 0u, 0xe4u, 0);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x1eu);
    sm4_destination(&builder, 0u, 4u, 1u);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_immediate_scalar(&builder, 256u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xa6u);
    sm5_resource_operand(&builder, 0x1eu, 0u, 1u, 1);
    sm4_source_scalar(&builder, 0u, 4u, 0u);
    sm4_source_scalar(&builder, 0u, 3u, 0u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    CHECK(name, !Ps4GcnCompileDxbc(builder.Data, builder.Len,
                                  NULL, 0u, NULL, 0u, NULL, 0u, 0u,
                                  &program));
    init_program_vm(&vm, &program, lanes);
    descriptor[0] = (uint32_t)memory_base;
    descriptor[1] = (uint32_t)(memory_base >> 32);
    descriptor[2] = sizeof(memory);
    memcpy(&table[0x88u], descriptor, sizeof(descriptor));
    Gcn2SemSetSgprs(&vm, 0u, (const uint32_t[]){(uint32_t)table_base,
                                                (uint32_t)(table_base >> 32)},
                    2u);
    Gcn2SemSetSgprs(&vm, 6u, descriptor, 4u);
    Gcn2SemSetSgprs(&vm, 10u, (const uint32_t[]){ACTIVE_LANES, 1u, 1u},
                    3u);
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        Gcn2SemSetLaneVgpr(&vm, 0u, lane, lane);
        Gcn2SemSetLaneVgpr(&vm, 1u, lane, 0u);
        Gcn2SemSetLaneVgpr(&vm, 2u, lane, 0u);
    }
    CHECK(name, !Gcn2SemMapMemory(&vm, memory_base, memory, sizeof(memory), 1));
    CHECK(name, !Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: GCN2 semantic VM: %s\n",
                name, Gcn2SemError(&vm));
        goto done;
    }
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        CHECK(name, memory[lane] == 0x100u + 2u * lane);
        CHECK(name, memory[64u + lane] == 0x100u + ACTIVE_LANES);
    }
    CHECK(name, memory[32] == 0x33u + ACTIVE_LANES);
    CHECK(name, vm.InstructionCounts[8][0x20u] != 0u);
    CHECK(name, vm.InstructionCounts[8][0x0du] != 0u);
    CHECK(name, vm.InstructionCounts[9][0x32u] != 0u);
    CHECK(name, vm.InstructionCounts[3][0x02u] != 0u);
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

static int
test_pixel_interpolation(void)
{
    const char *name = "DXBC PS perspective and flat interpolation";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    uint32_t flat, lane, component;

    for (flat = 0; flat < 2u; ++flat)
    {
        SM4_BUF builder;
        PS4_GCN_PROGRAM program = {0};
        GCN2_SEM_VM vm;
        uint32_t start;

        sm4_init(&builder, 0u);
        start = sm4_begin(&builder, 0x62u | (flat << 11));
        sm4_destination(&builder, 1u, 0u, 15u);
        sm4_end(&builder, start);
        start = sm4_begin(&builder, 0x65u);
        sm4_destination(&builder, 2u, 0u, 15u);
        sm4_end(&builder, start);
        sm4_mov(&builder, 2u, 0u, 15u, 1u, 0u, 0xe4u);
        sm4_instruction0(&builder, 0x3eu);
        sm4_finish(&builder);

        CHECK(name, !Ps4GcnCompileDxbc(builder.Data, builder.Len,
                                      NULL, 0u, NULL, 0u, NULL, 0u, 0u,
                                      &program));
        init_program_vm(&vm, &program, lanes);
        for (lane = 0; lane < ACTIVE_LANES; ++lane)
        {
            float i = (float)(lane % 4u) * 0.2f;
            float j = (float)(lane / 4u) * 0.3f;
            uint32_t i_bits, j_bits;
            memcpy(&i_bits, &i, sizeof(i_bits));
            memcpy(&j_bits, &j, sizeof(j_bits));
            Gcn2SemSetLaneVgpr(&vm, 0u, lane, i_bits);
            Gcn2SemSetLaneVgpr(&vm, 1u, lane, j_bits);
            for (component = 0; component < 4u; ++component)
            {
                float p0 = (float)(component + 1u);
                float p1 = p0 + 4.0f;
                float p2 = p0 + 8.0f;
                uint32_t bits;
                memcpy(&bits, &p0, sizeof(bits));
                Gcn2SemSetInterpPlane(&vm, 0u, component, 0u, lane, bits);
                memcpy(&bits, &p1, sizeof(bits));
                Gcn2SemSetInterpPlane(&vm, 0u, component, 1u, lane, bits);
                memcpy(&bits, &p2, sizeof(bits));
                Gcn2SemSetInterpPlane(&vm, 0u, component, 2u, lane, bits);
            }
        }
        if (Gcn2SemRun(&vm))
        {
            fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
            Ps4GcnFreeProgram(&program);
            return -1;
        }
        for (lane = 0; lane < ACTIVE_LANES; ++lane)
        {
            float i = (float)(lane % 4u) * 0.2f;
            float j = (float)(lane / 4u) * 0.3f;
            for (component = 0; component < 4u; ++component)
            {
                float expected = (float)(component + 1u);
                if (!flat)
                    expected += 4.0f * i + 8.0f * j;
                CHECK(name, !check_float_bits(
                    name, vm.Exports[0][lane][component], expected,
                    1.0e-5f, lane, 0u, component));
            }
        }
        CHECK(name, vm.InstructionCounts[4][flat ? 2u : 0u] > 0u);
        if (!flat)
            CHECK(name, vm.InstructionCounts[4][1u] > 0u);
        Ps4GcnFreeProgram(&program);
    }
    return 0;
}

static int
test_quad_derivatives(void)
{
    const char *name = "DXBC quad fine/coarse derivatives";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t start, lane, component;

    sm4_init(&builder, 0u);
    start = sm4_begin(&builder, 0x62u);
    sm4_destination(&builder, 1u, 0u, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x65u);
    sm4_destination(&builder, 2u, 0u, 15u);
    sm4_end(&builder, start);
    sm4_decl_temps(&builder, 1u);
    for (component = 0; component < 4u; ++component)
    {
        uint32_t opcode = component == 0u ? 0x7au :
                          component == 1u ? 0x7cu :
                          component == 2u ? 0x7bu : 0x7du;
        start = sm4_begin(&builder, opcode);
        sm4_destination(&builder, 0u, 0u, 1u << component);
        sm4_source_scalar(&builder, 1u, 0u, 0u);
        sm4_end(&builder, start);
    }
    sm4_mov(&builder, 2u, 0u, 15u, 0u, 0u, 0xe4u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    CHECK(name, !Ps4GcnCompileDxbc(builder.Data, builder.Len,
                                  NULL, 0u, NULL, 0u, NULL, 0u, 0u,
                                  &program));
    init_program_vm(&vm, &program, lanes);
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        static const float i[4] = {0.0f, 1.0f, 0.0f, 1.0f};
        static const float j[4] = {0.0f, 0.0f, 1.0f, 1.0f};
        uint32_t plane, bits;
        Gcn2SemSetLaneVgpr(&vm, 0u, lane, f32_bits(i[lane & 3u]));
        Gcn2SemSetLaneVgpr(&vm, 1u, lane, f32_bits(j[lane & 3u]));
        for (plane = 0; plane < 3u; ++plane)
        {
            float value = plane == 0u ? 0.0f :
                          plane == 1u ? 4.0f : 8.0f;
            memcpy(&bits, &value, sizeof(bits));
            Gcn2SemSetInterpPlane(&vm, 0u, 0u, plane, lane, bits);
        }
    }
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        Ps4GcnFreeProgram(&program);
        return -1;
    }
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        CHECK(name, !check_float_bits(
            name, vm.Exports[0][lane][0], 4.0f, 0.0f, lane, 0u, 0u));
        CHECK(name, !check_float_bits(
            name, vm.Exports[0][lane][1], 8.0f, 0.0f, lane, 0u, 1u));
        CHECK(name, !check_float_bits(
            name, vm.Exports[0][lane][2], 4.0f, 0.0f, lane, 0u, 2u));
        CHECK(name, !check_float_bits(
            name, vm.Exports[0][lane][3], 8.0f, 0.0f, lane, 0u, 3u));
    }
    CHECK(name, vm.InstructionCounts[8][0x35u] >= 8u);
    Ps4GcnFreeProgram(&program);
    return 0;
}

/* A shader with a derivative writes UAVs. Lanes 1 to 3 and 7 are helper pixels, and lane 5
 * discards itself, so that only lanes 0, 4 and 6 may write. A lock around the count shows that
 * a helper pixel does not wait for a value that it cannot store. The hidden counter of u2 gives
 * three values and takes them back. */
static int
test_helper_pixel_writes(void)
{
    const char *name = "DXBC pixel UAVs without writes of helper pixels";
    const uint64_t memory_base = UINT64_C(0x1000000), table_base = UINT64_C(0x2000000);
    const uint32_t descriptor[4] = {(uint32_t)memory_base, 0u, 256u, 0u};
    const uint32_t counter[4] = {(uint32_t)memory_base + 160u, 0u, 4u, 0u};
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t memory[64] = {0}, table[0x200] = {0};
    uint32_t start, lane;

    sm4_init(&builder, 0u);
    start = sm4_begin(&builder, 0x9du);
    sm5_resource_operand(&builder, 0x1eu, 1u, 0u, 1);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x9eu | (1u << 23));            /* dcl_uav_structured_opc u2, 4 */
    sm5_resource_operand(&builder, 0x1eu, 2u, 0u, 1);
    sm4_push(&builder, 4u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x62u);
    sm4_destination(&builder, 1u, 0u, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x65u);
    sm4_destination(&builder, 2u, 0u, 15u);
    sm4_end(&builder, start);
    sm4_decl_temps(&builder, 2u);
    sm4_unary(&builder, 0x7au, 0u, 1u, 15u, 1u, 0u, 0x00u);     /* deriv_rtx_coarse r1, v0.x */
    sm4_unary(&builder, 0x1cu, 0u, 0u, 1u, 1u, 0u, 0x00u);      /* ftou r0.x, v0.x: 4 * lane */
    sm4_binary_imm(&builder, 0x20u, 0u, 0u, 2u, 0u, 0u, 0u, 20u);
    start = sm4_begin(&builder, sm4_token(0x0du, 0, 1));        /* discard_nz r0.y */
    sm4_source_scalar(&builder, 0u, 0u, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xa6u);                         /* store_raw u1.x, r0.x, 42 */
    sm5_resource_operand(&builder, 0x1eu, 1u, 1u, 1);
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_immediate_scalar(&builder, 42u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x30u);                          /* loop */
    start = sm4_begin(&builder, 0xb8u);                         /* imm_atomic_exch r0.z, u1, 128, 1 */
    sm4_destination(&builder, 0u, 0u, 4u);
    sm5_resource_operand(&builder, 0x1eu, 1u, 1u, 1);
    sm4_immediate_scalar(&builder, 128u);
    sm4_immediate_scalar(&builder, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x1fu);                         /* if_z r0.z */
    sm4_source_scalar(&builder, 0u, 0u, 2u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xadu);                         /* atomic_iadd u1, 132, 1 */
    sm5_resource_operand(&builder, 0x1eu, 1u, 1u, 1);
    sm4_immediate_scalar(&builder, 132u);
    sm4_immediate_scalar(&builder, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xa6u);                         /* store_raw u1.x, 128, 0 */
    sm5_resource_operand(&builder, 0x1eu, 1u, 1u, 1);
    sm4_immediate_scalar(&builder, 128u);
    sm4_immediate_scalar(&builder, 0u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x02u);
    sm4_instruction0(&builder, 0x15u);
    sm4_instruction0(&builder, 0x16u);
    for (lane = 0; lane < 2u; ++lane)
    {
        start = sm4_begin(&builder, 0xb2u + lane);              /* imm_atomic_alloc/consume r0.w, u2 */
        sm4_destination(&builder, 0u, 0u, 8u);
        sm5_resource_operand(&builder, 0x1eu, 2u, 0u, 1);
        sm4_end(&builder, start);
        start = sm4_begin(&builder, 0x29u);                     /* ishl r0.w, 1, r0.w */
        sm4_destination(&builder, 0u, 0u, 8u);
        sm4_immediate_scalar(&builder, 1u);
        sm4_source_scalar(&builder, 0u, 0u, 3u);
        sm4_end(&builder, start);
        start = sm4_begin(&builder, 0xaau);                     /* atomic_or u1, 136 + 4 * n, r0.w */
        sm5_resource_operand(&builder, 0x1eu, 1u, 1u, 1);
        sm4_immediate_scalar(&builder, 136u + 4u * lane);
        sm4_source_scalar(&builder, 0u, 0u, 3u);
        sm4_end(&builder, start);
        start = sm4_begin(&builder, 0xadu);                     /* atomic_iadd u1, 144 + 4 * n, r0.w */
        sm5_resource_operand(&builder, 0x1eu, 1u, 1u, 1);
        sm4_immediate_scalar(&builder, 144u + 4u * lane);
        sm4_source_scalar(&builder, 0u, 0u, 3u);
        sm4_end(&builder, start);
    }
    sm4_mov(&builder, 2u, 0u, 15u, 0u, 1u, 0xe4u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    CHECK(name, !Ps4GcnCompileDxbc(builder.Data, builder.Len, NULL, 0u, NULL, 0u, NULL, 0u, 0u, &program));
    CHECK(name, program.UsedUavMask == 6u && program.UsedUavCounterMask == 4u);
    init_program_vm(&vm, &program, 0x71u);
    memcpy(&table[(0x600u + 32u) / 4u], descriptor, sizeof(descriptor));
    memcpy(&table[(0x580u + 32u) / 4u], counter, sizeof(counter));
    Gcn2SemSetSgprs(&vm, 0u, (const uint32_t[]){(uint32_t)table_base, 0u}, 2u);
    CHECK(name, !Gcn2SemMapMemory(&vm, memory_base, memory, sizeof(memory), 1));
    CHECK(name, !Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0));
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
        for (start = 0; start < 3u; ++start)
            Gcn2SemSetInterpPlane(&vm, 0u, 0u, start, lane, f32_bits(lane * 4.0f));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        Ps4GcnFreeProgram(&program);
        return -1;
    }
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
        CHECK(name, memory[lane] == ((0x51u >> lane) & 1u ? 42u : 0u));
    CHECK(name, memory[32] == 0u && memory[33] == 3u);
    for (lane = 0; lane < 4u; ++lane) /* Bits 0 to 2, each once. */
        CHECK(name, memory[34 + lane] == 7u);
    CHECK(name, memory[40] == 0u);
    CHECK(name, vm.ExportExec[0] == 0x51u);
    for (lane = 0; lane < ACTIVE_LANES; ++lane) /* The helper pixels still give the derivative. */
        if ((0x51u >> lane) & 1u)
            CHECK(name, vm.Exports[0][lane][0] == f32_bits(4.0f));
    Ps4GcnFreeProgram(&program);
    return 0;
}

static int
test_pixel_discard_mask(void)
{
    const char *name = "DXBC pixel discard restores export EXEC";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t start, lane, expected_lane;

    sm4_init(&builder, 0u);
    start = sm4_begin(&builder, 0x62u);
    sm4_destination(&builder, 1u, 0u, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x65u);
    sm4_destination(&builder, 2u, 0u, 15u);
    sm4_end(&builder, start);
    sm4_decl_temps(&builder, 1u);
    sm4_binary_imm(&builder, 0x31u, 0u, 0u, 1u,
                   1u, 0u, 0u, 0x3f000000u);
    start = sm4_begin(&builder, sm4_token(0x0du, 0, 1));
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_end(&builder, start);
    sm4_mov(&builder, 2u, 0u, 15u, 1u, 0u, 0x00u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    CHECK(name, !Ps4GcnCompileDxbc(builder.Data, builder.Len,
                                  NULL, 0u, NULL, 0u, NULL, 0u, 0u,
                                  &program));
    init_program_vm(&vm, &program, lanes);
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        float value = lane < 4u ? 0.25f : 0.75f;
        uint32_t bits;
        memcpy(&bits, &value, sizeof(bits));
        Gcn2SemSetInterpPlane(&vm, 0u, 0u, 0u, lane, bits);
        Gcn2SemSetInterpPlane(&vm, 0u, 0u, 1u, lane, bits);
        Gcn2SemSetInterpPlane(&vm, 0u, 0u, 2u, lane, bits);
    }
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        Ps4GcnFreeProgram(&program);
        return -1;
    }
    expected_lane = 0xf0u;
    CHECK(name, vm.ExportExec[0] == expected_lane);
    CHECK(name, vm.ExportMask[0] == 15u);
    for (lane = 4u; lane < ACTIVE_LANES; ++lane)
        CHECK(name, !check_float_bits(
            name, vm.Exports[0][lane][0], 0.75f, 0.0f, lane, 0u, 0u));
    Ps4GcnFreeProgram(&program);
    return 0;
}

static int
test_texture_sampling(void)
{
    const char *name = "DXBC texture T#/S# sampling";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    const uint64_t texture_base = UINT64_C(0x1001000);
    const uint64_t table_base = UINT64_C(0x2000000);
    const uint32_t width = 4u, height = 2u;
    float texture[8][4] = {{0}};
    uint32_t table[0x80] = {0};
    uint32_t descriptor[8] = {0};
    uint32_t sampler[4] = {2u | (2u << 3) | (2u << 6), 0u, 0u, 0u};
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    uint32_t filter, start, lane, component;
    int result = -1;

    for (component = 0; component < height * width; ++component)
    {
        texture[component][0] = (float)(component % width + component / width * 10u);
        texture[component][1] = texture[component][0] + 100.0f;
        texture[component][2] = texture[component][0] + 200.0f;
        texture[component][3] = texture[component][0] + 300.0f;
    }
    descriptor[0] = (uint32_t)(texture_base >> 8);
    descriptor[1] = (uint32_t)((texture_base >> 40) & 0xffu) |
                    (0x0eu << 20) | (7u << 26);
    descriptor[2] = (width - 1u) | ((height - 1u) << 14);
    descriptor[3] = 4u | (5u << 3) | (6u << 6) | (7u << 9); /* No image type, like an unbound slot. */
    descriptor[4] = (width - 1u) << 13;

    sm4_init(&builder, 0u);
    start = sm4_begin(&builder, 0x5au);
    sm5_resource_operand(&builder, 6u, 0u, 0u, 1);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x58u | (3u << 11));
    sm5_resource_operand(&builder, 7u, 0u, 0u, 1);
    sm4_push(&builder, 0x5555u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x62u);
    sm4_destination(&builder, 1u, 0u, 3u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x65u);
    sm4_destination(&builder, 2u, 0u, 15u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x45u);
    sm4_destination(&builder, 2u, 0u, 15u);
    sm4_source(&builder, 1u, 0u, sm4_swizzle(0, 1, 0, 0));
    sm5_resource_operand(&builder, 7u, 0u, 0xe4u, 0);
    sm5_resource_operand(&builder, 6u, 0u, 0u, 0);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    CHECK(name, !Ps4GcnCompileDxbc(builder.Data, builder.Len,
                                  NULL, 0u, NULL, 0u, NULL, 0u, 0u,
                                  &program));
    for (filter = 0; filter < 2u; ++filter)
    {
        GCN2_SEM_VM vm;
        sampler[2] = (filter << 20) | (filter << 22);
        memcpy(&table[0x50u], sampler, sizeof(sampler));
        init_program_vm(&vm, &program, lanes);
        Gcn2SemSetSgprs(&vm, 0u, (const uint32_t[]){(uint32_t)table_base,
                                                    (uint32_t)(table_base >> 32)},
                        2u);
        Gcn2SemSetSgprs(&vm, 6u, descriptor, 8u);
        CHECK(name, !Gcn2SemMapMemory(&vm, texture_base, texture,
                                      sizeof(texture), 0));
        CHECK(name, !Gcn2SemMapMemory(&vm, table_base, table,
                                      sizeof(table), 0));
        for (lane = 0; lane < ACTIVE_LANES; ++lane)
        {
            float i = 0.0f, j = 0.0f;
            float u = (lane == 0u ? 0.125f :
                       lane == 1u ? 0.25f :
                       lane == 2u ? 0.375f :
                       lane == 3u ? 0.5f :
                       lane == 4u ? 0.625f :
                       lane == 5u ? 0.75f :
                       lane == 6u ? 0.875f : 0.0f);
            float v = lane == 7u ? 0.75f : 0.25f;
            uint32_t bits;
            (void)i;
            (void)j;
            Gcn2SemSetLaneVgpr(&vm, 0u, lane, 0u);
            Gcn2SemSetLaneVgpr(&vm, 1u, lane, 0u);
            memcpy(&bits, &u, sizeof(bits));
            Gcn2SemSetInterpPlane(&vm, 0u, 0u, 0u, lane, bits);
            Gcn2SemSetInterpPlane(&vm, 0u, 0u, 1u, lane, bits);
            Gcn2SemSetInterpPlane(&vm, 0u, 0u, 2u, lane, bits);
            memcpy(&bits, &v, sizeof(bits));
            Gcn2SemSetInterpPlane(&vm, 0u, 1u, 0u, lane, bits);
            Gcn2SemSetInterpPlane(&vm, 0u, 1u, 1u, lane, bits);
            Gcn2SemSetInterpPlane(&vm, 0u, 1u, 2u, lane, bits);
        }
        if (Gcn2SemRun(&vm))
        {
            fprintf(stderr, "FAIL [%s filter=%u]: %s\n",
                    name, filter, Gcn2SemError(&vm));
            goto done;
        }
        for (lane = 0; lane < ACTIVE_LANES; ++lane)
        {
            static const float uv[][2] = {
                {0.125f, 0.25f}, {0.25f, 0.25f},
                {0.375f, 0.25f}, {0.5f, 0.25f},
                {0.625f, 0.25f}, {0.75f, 0.25f},
                {0.875f, 0.25f}, {0.0f, 0.75f}
            };
            float sample_x = uv[lane][0] * width;
            float sample_y = uv[lane][1] * height;
            int raw_x0 = (int)floorf(sample_x - (filter ? 0.5f : 0.0f));
            int raw_y0 = (int)floorf(sample_y - (filter ? 0.5f : 0.0f));
            uint32_t x0 = raw_x0 < 0 ? 0u :
                raw_x0 >= (int)width ? width - 1u : (uint32_t)raw_x0;
            uint32_t y0 = raw_y0 < 0 ? 0u :
                raw_y0 >= (int)height ? height - 1u : (uint32_t)raw_y0;
            int raw_x1 = raw_x0 + 1;
            int raw_y1 = raw_y0 + 1;
            uint32_t x1 = raw_x1 < 0 ? 0u :
                raw_x1 >= (int)width ? width - 1u : (uint32_t)raw_x1;
            uint32_t y1 = raw_y1 < 0 ? 0u :
                raw_y1 >= (int)height ? height - 1u : (uint32_t)raw_y1;
            float fx = filter ? sample_x - 0.5f - (float)raw_x0 : 0.0f;
            float fy = filter ? sample_y - 0.5f - (float)raw_y0 : 0.0f;
            float expected =
                texture[y0 * width + x0][0] * (1.0f - fx) * (1.0f - fy) +
                texture[y0 * width + x1][0] * fx * (1.0f - fy) +
                texture[y1 * width + x0][0] * (1.0f - fx) * fy +
                texture[y1 * width + x1][0] * fx * fy;
            CHECK(name, !check_float_bits(name, vm.Exports[0][lane][0],
                                          expected, 1.0e-5f,
                                          lane, 0u, 0u));
        }
        CHECK(name, vm.InstructionCounts[10][0x20u] != 0u);
    }
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

static int
test_image_store_and_atomic(void)
{
    const char *name = "DXBC typed UAV image store and atomic";
    const uint64_t lanes = (UINT64_C(1) << ACTIVE_LANES) - 1u;
    const uint64_t image_base_address = UINT64_C(0x3000000);
    const uint64_t table_base_address = UINT64_C(0x4000000);
    uint32_t pixels[16][4] = {{0}};
    uint32_t table[0x100] = {0};
    uint32_t descriptor[8] = {0};
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t start, lane;
    int result = -1;

    descriptor[0] = (uint32_t)(image_base_address >> 8);
    descriptor[1] = (uint32_t)((image_base_address >> 40) & 0xffu) |
                    (0x0eu << 20) | (4u << 26);
    descriptor[2] = 7u | (1u << 14);
    descriptor[3] = 4u | (5u << 3) | (6u << 6) | (7u << 9); /* No image type, like an unbound slot. */
    descriptor[4] = 7u << 13;
    memcpy(&table[0x80u], descriptor, sizeof(descriptor));

    sm4_init(&builder, 5u);
    start = sm4_begin(&builder, 0x9bu);
    sm4_push(&builder, ACTIVE_LANES);
    sm4_push(&builder, 1u);
    sm4_push(&builder, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x9cu | (3u << 11));
    sm5_resource_operand(&builder, 0x1eu, 0u, 0u, 1);
    sm4_push(&builder, 0x4444u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x5fu);
    sm5_system_declaration(&builder, 0x20u, 7u);
    sm4_end(&builder, start);
    sm4_decl_temps(&builder, 2u);
    start = sm4_begin(&builder, 0xa4u);
    sm5_resource_operand(&builder, 0x1eu, 0u, 15u, 1);
    sm5_system_source(&builder, 0x20u,
                       sm4_swizzle(0u, 1u, 0u, 0u));
    sm5_system_source(&builder, 0x20u, 0u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xadu);
    sm5_resource_operand(&builder, 0x1eu, 0u, 1u, 1);
    sm5_system_source(&builder, 0x20u,
                       sm4_swizzle(0u, 1u, 0u, 0u));
    sm4_immediate_scalar(&builder, 3u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xa3u);
    sm4_destination(&builder, 0u, 0u, 1u);
    sm5_system_source(&builder, 0x20u,
                       sm4_swizzle(0u, 1u, 0u, 0u));
    sm5_resource_operand(&builder, 0x1eu, 0u, 0xe4u, 0);
    sm4_end(&builder, start);
    sm4_mov(&builder, 0u, 1u, 1u, 0x20u, 0u, 0u);
    start = sm4_begin(&builder, 0x36u);
    sm4_destination(&builder, 0u, 1u, 2u);
    sm4_immediate_scalar(&builder, 1u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xa4u);
    sm5_resource_operand(&builder, 0x1eu, 0u, 15u, 1);
    sm4_source(&builder, 0u, 1u, sm4_swizzle(0u, 1u, 0u, 0u));
    sm4_source_scalar(&builder, 0u, 0u, 0u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    CHECK(name, !Ps4GcnCompileDxbc(builder.Data, builder.Len,
                                  NULL, 0u, NULL, 0u, NULL, 0u, 0u,
                                  &program));
    init_program_vm(&vm, &program, lanes);
    Gcn2SemSetSgprs(&vm, 0u, (const uint32_t[]){
        (uint32_t)table_base_address,
        (uint32_t)(table_base_address >> 32)}, 2u);
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        Gcn2SemSetLaneVgpr(&vm, 0u, lane, lane);
        Gcn2SemSetLaneVgpr(&vm, 1u, lane, 0u);
        Gcn2SemSetLaneVgpr(&vm, 2u, lane, 0u);
    }
    CHECK(name, !Gcn2SemMapMemory(&vm, image_base_address, pixels,
                                  sizeof(pixels), 1));
    CHECK(name, !Gcn2SemMapMemory(&vm, table_base_address, table,
                                  sizeof(table), 0));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    for (lane = 0; lane < ACTIVE_LANES; ++lane)
    {
        if (pixels[lane][0] != lane + 3u)
        {
            fprintf(stderr,
                    "FAIL [%s]: pixel[%u].x = %u, expected %u\n",
                    name, lane, pixels[lane][0], lane + 3u);
            goto done;
        }
        if (pixels[8u + lane][0] != lane + 3u)
        {
            fprintf(stderr,
                    "FAIL [%s]: loaded pixel[%u].x = %u, expected %u\n",
                    name, lane + 8u, pixels[8u + lane][0], lane + 3u);
            goto done;
        }
    }
    CHECK(name, vm.InstructionCounts[10][0x00u] != 0u);
    CHECK(name, vm.InstructionCounts[10][0x08u] != 0u);
    CHECK(name, vm.InstructionCounts[10][0x11u] != 0u);
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

static void
set_buffer_descriptor(uint32_t descriptor[4], uint64_t base,
                      uint32_t bytes)
{
    descriptor[0] = (uint32_t)base;
    descriptor[1] = (uint32_t)(base >> 32);
    descriptor[2] = bytes;
    descriptor[3] = 0u;
}

/* Two patches of three control points: indexed vertices, a per-instance element,
 * and an early return. LDS must hold only what the hull shader reads. */
static int
test_vertex_shader_as_ls(void)
{
    enum { Vertices = 6, Guard = 0xcdcdcdcd };
    const char *name = "DXBC vertex shader as LS";
    const uint64_t table_base = UINT64_C(0x100000), vertex_base = UINT64_C(0x200000);
    const uint64_t instance_base = UINT64_C(0x300000);
    const uint32_t indices[Vertices] = {4u, 0u, 2u, 1u, 3u, 0u};
    const uint32_t start_vertex = 1u, start_instance = 2u, instance = 1u;
    const PS4_GCN_INPUT_ELEMENT elements[] = {
        {0u, 4u, 2u, 0u, 0u, 0u}, /* v0: R32G32B32A32_FLOAT, per vertex */
        {1u, 0u, 16u, 1u, 1u, 1u} /* v1: R32G32_FLOAT, per instance */
    };
    PS4_GCN_LS_LAYOUT layout = {0};
    uint32_t vertices[8][5], instances[4][2], table[32] = {0};
    uint32_t vertex_desc[4], table_address[2] = {(uint32_t)table_base, 0u};
    PS4_GCN_PROGRAM program = {0};
    SM4_BUF builder;
    static GCN2_SEM_VM vm;
    uint32_t start, lane, component, i;
    int result = -1;

    for (i = 0u; i < 8u; ++i)
        for (component = 0u; component < 5u; ++component)
            vertices[i][component] = component == 4u ? i & 1u : f32_bits((float)(10u * i + component));
    for (i = 0u; i < 4u; ++i)
        for (component = 0u; component < 2u; ++component)
            instances[i][component] = f32_bits((float)(1000u + 10u * i + component));

    sm4_init(&builder, 1u);
    for (i = 0u; i < 2u; ++i)
    {
        start = sm4_begin(&builder, 0x5fu);
        sm4_destination(&builder, 1u, i, i ? 3u : 15u);
        sm4_end(&builder, start);
    }
    sm4_destination_declaration(&builder, 0x60u, 2u, 1u, 1, PS4_SV_INSTANCE_ID);
    sm4_decl_outputs(&builder, 4u);
    sm4_mov(&builder, 2u, 0u, 15u, 1u, 0u, 0xe4u);
    sm4_mov(&builder, 2u, 1u, 15u, 1u, 0u, 0xe4u);
    start = sm4_begin(&builder, sm4_token(0x3fu, 0, 1)); /* retc_nz v0.w */
    sm4_source_scalar(&builder, 1u, 0u, 3u);
    sm4_end(&builder, start);
    sm4_mov(&builder, 2u, 3u, 3u, 1u, 1u, 0xe4u);
    sm4_mov(&builder, 2u, 3u, 8u, 1u, 2u, 0x00u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    /* The HS reads o0.xyz and o3.xyw. Nothing reads o1 and o2. */
    memset(layout.Slot, PS4_GCN_LS_UNUSED_SLOT, sizeof(layout.Slot));
    layout.InputMask[0] = 7u;
    layout.InputMask[3] = 11u;
    layout.Slot[0] = 0u;
    layout.Slot[3] = 1u;
    layout.VertexBytes = 32u;
    if (Ps4GcnCompileDxbcLs(builder.Data, builder.Len, elements, 2u, &layout, &program))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, program.ErrorMsg);
        return -1;
    }
    if (program.Stage != PS4_GCN_STAGE_LS || ((program.PgmRsrc1 >> 24) & 3u) != 3u || program.ParamCount)
        goto done;

    set_buffer_descriptor(vertex_desc, vertex_base, sizeof(vertices));
    set_buffer_descriptor(&table[(PS4_3D_VS_TBL_VB_OFFSET + 16u) / 4u], instance_base, sizeof(instances));
    init_program_vm(&vm, &program, (1u << Vertices) - 1u);
    memset(vm.Lds, 0xcd, sizeof(vm.Lds));
    Gcn2SemSetSgprs(&vm, 0u, table_address, 2u);
    Gcn2SemSetSgprs(&vm, 6u, vertex_desc, 4u);
    vm.Sgprs[10] = start_vertex;
    vm.Sgprs[11] = start_instance;
    vm.Sgprs[12] = sizeof(vertices[0]);
    vm.Sgprs[13] = sizeof(instances[0]);
    for (lane = 0u; lane < Vertices; ++lane)
    {
        Gcn2SemSetLaneVgpr(&vm, 0u, lane, indices[lane]);
        Gcn2SemSetLaneVgpr(&vm, 1u, lane, lane); /* RelAutoIndex */
        Gcn2SemSetLaneVgpr(&vm, 2u, lane, 0xdeadu); /* InstanceID / StepRate0 */
        Gcn2SemSetLaneVgpr(&vm, 3u, lane, instance);
    }
    if (Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0) ||
        Gcn2SemMapMemory(&vm, vertex_base, vertices, sizeof(vertices), 0) ||
        Gcn2SemMapMemory(&vm, instance_base, instances, sizeof(instances), 0) || Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    for (lane = 0u; lane <= Vertices; ++lane)
    {
        const uint32_t *vertex = vertices[(lane < Vertices ? indices[lane] : 0u) + start_vertex];
        const uint32_t *per_instance = instances[start_instance + instance];
        const int returned = vertex[4] != 0u;
        uint32_t expected[8] = {vertex[1], vertex[2], vertex[3], Guard,
            returned ? 0u : per_instance[0], returned ? 0u : per_instance[1], Guard, returned ? 0u : instance};

        for (component = 0u; component < 8u; ++component)
        {
            uint32_t value, want = lane < Vertices ? expected[component] : Guard;
            memcpy(&value, vm.Lds + 32u * lane + 4u * component, sizeof(value));
            if (value != want)
            {
                fprintf(stderr, "FAIL [%s]: vertex %u DWORD %u = 0x%08x, expected 0x%08x\n",
                        name, lane, component, value, want);
                goto done;
            }
        }
    }
    result = 0;
done:
    if (result)
        fprintf(stderr, "FAIL [%s]: LS program or LDS layout\n", name);
    Ps4GcnFreeProgram(&program);
    return result;
}

/* Without an instance ID the hardware loads only v0 and v1. */
static int
test_vertex_id_as_ls(void)
{
    const char *name = "DXBC SV_VertexID shader as LS";
    PS4_GCN_LS_LAYOUT layout = {.InputMask = {1u}, .VertexBytes = PS4_GCN_LS_SLOT_BYTES};
    PS4_GCN_PROGRAM program = {0};
    SM4_BUF builder;
    static GCN2_SEM_VM vm;
    uint32_t lane, values[4 * 3] = {0};
    int failed;

    memset(layout.Slot + 1u, PS4_GCN_LS_UNUSED_SLOT, sizeof(layout.Slot) - 1u);
    sm4_init(&builder, 1u);
    sm4_destination_declaration(&builder, 0x60u, 0u, 1u, 1, PS4_SV_VERTEX_ID);
    sm4_decl_outputs(&builder, 1u);
    sm4_mov(&builder, 2u, 0u, 15u, 1u, 0u, 0x00u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);
    CHECK(name, !Ps4GcnCompileDxbcLs(builder.Data, builder.Len, NULL, 0u, &layout, &program));
    init_program_vm(&vm, &program, 7u);
    for (lane = 0u; lane < 3u; ++lane)
    {
        Gcn2SemSetLaneVgpr(&vm, 0u, lane, 70u + lane);
        Gcn2SemSetLaneVgpr(&vm, 1u, lane, 2u - lane);
    }
    failed = Gcn2SemRun(&vm) || ((program.PgmRsrc1 >> 24) & 3u) != 1u;
    memcpy(values, vm.Lds, sizeof(values));
    Ps4GcnFreeProgram(&program);
    CHECK(name, !failed && values[0] == 72u && values[4] == 71u && values[8] == 70u);
    return 0;
}

static int
test_point_geometry_shader(void)
{
    static const uint32_t gs[] = {
        0x00020040u, 23u, 0x0100085du, 0x0100085cu, 0x0200005eu, 1u,
        0x05000061u, 0x002010f2u, 1u, 3u, 1u, 0x04000067u, 0x001020f2u,
        0u, 1u, 0x06000036u, 0x001020f2u, 0u, 0x00201e46u, 0u, 3u,
        0x01000014u, 0x0100003eu
    };
    const char *name = "DXBC point geometry shader ESGS/GSVS ring";
    const uint64_t input_base = UINT64_C(0x8000000);
    const uint64_t output_base = UINT64_C(0x9000000);
    uint32_t input[256] = {0};
    uint32_t output[16] = {0};
    uint32_t copy_ring[256] = {0};
    const uint64_t copy_base = UINT64_C(0xa000000);
    uint32_t input_desc[4], output_desc[4];
    uint32_t copy_desc[4];
    PS4_GCN_POINT_GS_LAYOUT layout;
    PS4_GCN_PROGRAM geometry = {0}, copy_vs = {0};
    GCN2_SEM_VM vm;
    uint32_t component;
    int result = -1;

    input[0] = 0x3f800000u;
    input[64] = 0x40000000u;
    input[128] = 0x40400000u;
    input[192] = 0x40800000u;
    CHECK(name, !Ps4GcnCompileDxbcPointGs(
        gs, (uint32_t)ARRAY_SIZE(gs), &layout, &geometry, &copy_vs));
    CHECK(name, layout.EsItemDwords == 4u &&
                layout.GsVertexDwords == 4u);
    set_buffer_descriptor(input_desc, input_base, sizeof(input));
    set_buffer_descriptor(output_desc, output_base, sizeof(output));
    init_program_vm(&vm, &geometry, 1u);
    Gcn2SemSetSgprs(&vm, 0u, input_desc, 4u);
    Gcn2SemSetSgprs(&vm, 4u, output_desc, 4u);
    vm.Sgprs[8] = 0u;
    vm.Sgprs[9] = 0u;
    Gcn2SemSetLaneVgpr(&vm, 0u, 0u, 0u);
    Gcn2SemSetLaneVgpr(&vm, 1u, 0u, 0u);
    Gcn2SemSetLaneVgpr(&vm, 2u, 0u, 0u);
    CHECK(name, !Gcn2SemMapMemory(&vm, input_base, input, sizeof(input), 0));
    CHECK(name, !Gcn2SemMapMemory(&vm, output_base, output,
                                  sizeof(output), 1));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    for (component = 0; component < 4u; ++component)
        CHECK(name, output[component] == input[component * 64u]);

    for (component = 0; component < 4u; ++component)
        copy_ring[component * 16u] = output[component];
    set_buffer_descriptor(copy_desc, copy_base, sizeof(copy_ring));
    init_program_vm(&vm, &copy_vs, 1u);
    Gcn2SemSetSgprs(&vm, 0u, copy_desc, 4u);
    Gcn2SemSetLaneVgpr(&vm, 0u, 0u, 0u);
    CHECK(name, !Gcn2SemMapMemory(&vm, copy_base, copy_ring,
                                  sizeof(copy_ring), 0));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s copy VS]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    for (component = 0; component < 4u; ++component)
        if (vm.Exports[12][0][component] != output[component])
        {
            fprintf(stderr,
                    "FAIL [%s copy VS]: position.%c = %08x, expected %08x\n",
                    name, "xyzw"[component],
                    vm.Exports[12][0][component], output[component]);
            goto done;
        }
    result = 0;
done:
    Ps4GcnFreeProgram(&geometry);
    Ps4GcnFreeProgram(&copy_vs);
    return result;
}

static void
sm4_input_vertex(SM4_BUF *builder, uint32_t selection, uint32_t vertex, uint32_t reg)
{
    sm4_push(builder, selection | (1u << 12) | (2u << 20));
    sm4_push(builder, vertex);
    sm4_push(builder, reg);
}

/* v[r<temp>.x + vertex][r<temp>.y + reg].xyzw with selectable relative indices */
static void
sm4_mov_dynamic_input(SM4_BUF *builder, uint32_t output, uint32_t temp, int relative_vertex,
                      uint32_t vertex, int relative_register, uint32_t reg)
{
    uint32_t start = sm4_begin(builder, 0x36u);

    sm4_destination(builder, 2u, output, 15u);
    sm4_push(builder, 0x00000e46u | (1u << 12) | (2u << 20) |
                      (relative_vertex ? 3u << 22 : 0u) | (relative_register ? 3u << 25 : 0u));
    sm4_push(builder, vertex);
    if (relative_vertex)
        sm4_source_scalar(builder, 0u, temp, 0u);
    sm4_push(builder, reg);
    if (relative_register)
        sm4_source_scalar(builder, 0u, temp, 1u);
    sm4_end(builder, start);
}

static int
test_dynamic_geometry_shader(void)
{
    const char *name = "DXBC geometry shader dynamic input indexing and bounded emits";
    enum { Lanes = 6, Vertices = 3, Registers = 3, MaxVertices = 2 };
    /* Relative vertex, relative register, return before emitting. */
    static const uint32_t selectors[Lanes][3] = {
        {0u, 0u, 0u}, {1u, 1u, 0u}, {2u, 0u, 0u}, {0u, 1u, 1u}, {3u, 0u, 0u}, {1u, 2u, 0u}
    };
    const uint64_t input_base = UINT64_C(0x8000000), output_base = UINT64_C(0x9000000);
    static uint32_t input[4096], output[64];
    uint32_t input_desc[4], output_desc[4], start, lane, vertex, reg, component;
    SM4_BUF builder;
    PS4_GCN_POINT_GS_LAYOUT layout;
    PS4_GCN_PROGRAM geometry = {0}, copy_vs = {0};
    static GCN2_SEM_VM vm;
    int result = -1;

    sm4_init(&builder, 2u);
    /* The immediate constant buffer precedes the other declarations. */
    sm4_push(&builder, 0x35u | (3u << 11));
    sm4_push(&builder, 6u);
    for (component = 0u; component < 4u; ++component)
        sm4_push(&builder, 0x40000000u + component);
    for (reg = 0u; reg < Registers; ++reg)
    {
        start = sm4_begin(&builder, reg ? 0x5fu : 0x61u);
        sm4_input_vertex(&builder, 0xf2u, Vertices, reg);
        if (!reg)
            sm4_push(&builder, PS4_SV_POSITION);
        sm4_end(&builder, start);
    }
    start = sm4_begin(&builder, 0x5bu);
    sm4_input_vertex(&builder, 0xf2u, Vertices, 1u);
    sm4_push(&builder, 2u);
    sm4_end(&builder, start);
    sm4_decl_temps(&builder, 1u);
    start = sm4_begin(&builder, 0x69u); /* x0[2].xyzw */
    sm4_push(&builder, 0u);
    sm4_push(&builder, 2u);
    sm4_push(&builder, 4u);
    sm4_end(&builder, start);
    sm4_push(&builder, 0x0100185du);
    sm4_push(&builder, 0x0100285cu);
    sm4_decl_outputs(&builder, 4u);
    sm4_push(&builder, 0x0200005eu);
    sm4_push(&builder, MaxVertices);
    /* r0 = v[0][0]: the selectors of this lane */
    start = sm4_begin(&builder, 0x36u);
    sm4_destination(&builder, 0u, 0u, 15u);
    sm4_input_vertex(&builder, 0xe46u, 0u, 0u);
    sm4_end(&builder, start);
    sm4_mov_dynamic_input(&builder, 0u, 0u, 1, 0u, 0, 1u);
    sm4_mov_dynamic_input(&builder, 1u, 0u, 0, 2u, 1, 1u);
    sm4_mov_dynamic_input(&builder, 2u, 0u, 1, 0u, 1, 1u);
    start = sm4_begin(&builder, 0x36u); /* mov o3, icb[0] */
    sm4_destination(&builder, 2u, 3u, 15u);
    sm4_source(&builder, 9u, 0u, sm4_swizzle(0u, 1u, 2u, 3u));
    sm4_end(&builder, start);
    start = sm4_begin(&builder, sm4_token(0x3fu, 0, 1)); /* retc_nz r0.z */
    sm4_source_scalar(&builder, 0u, 0u, 2u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x13u);
    sm4_instruction0(&builder, 0x09u);
    sm4_instruction0(&builder, 0x14u);
    sm4_instruction0(&builder, 0x14u); /* Past maxvertexcount */
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    if (Ps4GcnCompileDxbcPointGs(builder.Data, builder.Len, &layout, &geometry, &copy_vs))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, geometry.ErrorMsg);
        return -1;
    }
    CHECK(name, layout.InputVertices == Vertices && layout.EsItemDwords == Registers * 4u &&
                layout.GsVertexDwords == 16u);
    set_buffer_descriptor(input_desc, input_base, sizeof(input));
    set_buffer_descriptor(output_desc, output_base, sizeof(output));
    for (lane = 0u; lane <= Lanes; ++lane)
    {
        /* The last pass runs a whole wave whose lanes all return early. */
        const int returns = lane == Lanes || selectors[lane][2];
        const uint32_t which = lane == Lanes ? 3u : lane;

        for (vertex = 0u; vertex < Vertices; ++vertex)
            for (reg = 0u; reg < Registers; ++reg)
                for (component = 0u; component < 4u; ++component)
                    input[vertex + (reg * 4u + component) * 64u] =
                        !vertex && !reg ? (component < 3u ? selectors[which][component] : 0u) :
                        0x100u * vertex + 0x10u * reg + component;
        memset(output, 0xff, sizeof(output));
        init_program_vm(&vm, &geometry,
                    lane == Lanes ? UINT64_MAX : UINT64_C(1) << lane);
        Gcn2SemSetSgprs(&vm, 0u, input_desc, 4u);
        Gcn2SemSetSgprs(&vm, 4u, output_desc, 4u);
        for (start = 0u; start < GCN2_SEM_MAX_LANES; ++start)
        {
            Gcn2SemSetLaneVgpr(&vm, 1u, start, 1u);
            Gcn2SemSetLaneVgpr(&vm, 2u, start, 0xdeadu); /* Primitive ID */
            Gcn2SemSetLaneVgpr(&vm, 3u, start, 2u);
        }
        CHECK(name, !Gcn2SemMapMemory(&vm, input_base, input, sizeof(input), 0) &&
                    !Gcn2SemMapMemory(&vm, output_base, output, sizeof(output), 1));
        if (Gcn2SemRun(&vm))
        {
            fprintf(stderr, "FAIL [%s] lane %u: %s\n", name, lane, Gcn2SemError(&vm));
            goto done;
        }
        if (returns)
        {
            CHECK(name, vm.MessageCount == 1u && vm.Messages[0] == 3u && output[0] == UINT32_MAX);
            continue;
        }
        CHECK(name, vm.MessageCount == 4u && vm.Messages[0] == 0x22u && vm.Messages[1] == 0x12u &&
                    vm.Messages[2] == 0x32u && vm.Messages[3] == 3u);
        for (component = 0u; component < 4u; ++component)
            for (vertex = 0u; vertex < MaxVertices; ++vertex)
            {
                const uint32_t v = selectors[which][0], r = selectors[which][1];
                const uint32_t expected[4] = {
                    v < Vertices ? 0x100u * v + 0x10u + component : 0u,
                    r < 2u ? 0x200u + 0x10u * (r + 1u) + component : 0u,
                    v < Vertices && r < 2u ? 0x100u * v + 0x10u * (r + 1u) + component : 0u,
                    0x40000000u + component
                };
                for (reg = 0u; reg < 4u; ++reg)
                    if (output[(reg * 4u + component) * MaxVertices + vertex] != expected[reg])
                    {
                        fprintf(stderr, "FAIL [%s]: lane %u vertex %u o%u.%c = %08x, expected %08x\n",
                                name, lane, vertex, reg, "xyzw"[component],
                                output[(reg * 4u + component) * MaxVertices + vertex], expected[reg]);
                        goto done;
                    }
            }
    }
    result = 0;
done:
    Ps4GcnFreeProgram(&geometry);
    Ps4GcnFreeProgram(&copy_vs);
    return result;
}

static int
test_geometry_shader_resources(void)
{
    const char *name = "DXBC geometry shader constant buffers, SRVs and samplers";
    enum { Buffers = 5, Outputs = 4 };
    /* The PS table layout, which the GS table shares. */
    static const uint32_t cb_slots[Buffers] = {0u, 2u, 4u, 6u, 13u};
    static const uint32_t cb_offsets[Buffers] = {0x00u, 0x20u, 0x200u, 0x220u, 0x290u};
    const uint64_t input_base = UINT64_C(0x8000000), output_base = UINT64_C(0x9000000);
    const uint64_t table_base = UINT64_C(0x200000000), cb_base = UINT64_C(0x3000000);
    const uint64_t raw_base = UINT64_C(0x4000000), texture_base = UINT64_C(0x1001000);
    const uint32_t gsvs_offset = 64u;
    uint32_t input[256] = {0}, output[64], table[0x4e0 / 4] = {0}, raw[8];
    uint32_t constants[Buffers][16], ring_desc[8];
    uint32_t table_address[2] = {(uint32_t)table_base, (uint32_t)(table_base >> 32)};
    float texture[8][4];
    SM4_BUF builder;
    PS4_GCN_POINT_GS_LAYOUT layout;
    PS4_GCN_PROGRAM geometry = {0}, copy_vs = {0};
    static GCN2_SEM_VM vm;
    uint32_t i, component, start;
    int result = -1;

    for (i = 0u; i < 8u; ++i)
    {
        raw[i] = 0x500u + i;
        for (component = 0u; component < 4u; ++component)
            texture[i][component] = (float)(10u * i + component);
    }
    for (i = 0u; i < Buffers * 16u; ++i)
        constants[i / 16u][i % 16u] = 0x1000u + i;

    sm4_init(&builder, 2u);
    for (i = 0u; i < Buffers; ++i)
    {
        start = sm4_begin(&builder, 0x59u);
        sm4_constant_buffer(&builder, cb_slots[i], 4u, 0xe4u);
        sm4_end(&builder, start);
    }
    start = sm4_begin(&builder, 0x5au); /* s0, s5 */
    sm5_resource_operand(&builder, 6u, 0u, 0u, 1);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x5au);
    sm5_resource_operand(&builder, 6u, 5u, 0u, 1);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x58u | (3u << 11)); /* Texture2D t3 */
    sm5_resource_operand(&builder, 7u, 3u, 0u, 1);
    sm4_push(&builder, 0x5555u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0xa1u); /* ByteAddressBuffer t9 */
    sm5_resource_operand(&builder, 7u, 9u, 0u, 1);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x61u);
    sm4_input_vertex(&builder, 0xf2u, 1u, 0u);
    sm4_push(&builder, PS4_SV_POSITION);
    sm4_end(&builder, start);
    sm4_decl_temps(&builder, 1u);
    sm4_push(&builder, 0x0100085du);
    sm4_push(&builder, 0x0100085cu);
    sm4_decl_outputs(&builder, Outputs);
    sm4_push(&builder, 0x0200005eu);
    sm4_push(&builder, 1u);
    start = sm4_begin(&builder, 0x36u); /* r0 = v[0][0] */
    sm4_destination(&builder, 0u, 0u, 15u);
    sm4_input_vertex(&builder, 0xe46u, 0u, 0u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x1eu); /* o0 = cb0[1] + cb13[3] */
    sm4_destination(&builder, 2u, 0u, 15u);
    sm4_constant_buffer(&builder, 0u, 1u, 0xe4u);
    sm4_constant_buffer(&builder, 13u, 3u, 0xe4u);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x36u); /* o1 = cb4[2] */
    sm4_destination(&builder, 2u, 1u, 15u);
    sm4_constant_buffer(&builder, 4u, 2u, 0xe4u);
    sm4_end(&builder, start);
    for (i = 0u; i < 2u; ++i) /* o2 = t3.SampleLevel(s0 or s5, r0.xy, 0) */
    {
        start = sm4_begin(&builder, 0x48u);
        sm4_destination(&builder, 2u, 2u, i ? 12u : 3u);
        sm4_source(&builder, 0u, 0u, 0xe4u);
        sm5_resource_operand(&builder, 7u, 3u, 0xe4u, 0);
        sm5_resource_operand(&builder, 6u, i ? 5u : 0u, 0u, 0);
        sm4_immediate_scalar(&builder, 0u);
        sm4_end(&builder, start);
    }
    start = sm4_begin(&builder, 0xa5u); /* o3 = t9.Load4(r0.z) */
    sm4_destination(&builder, 2u, 3u, 15u);
    sm4_source_scalar(&builder, 0u, 0u, 2u);
    sm5_resource_operand(&builder, 7u, 9u, 0xe4u, 0);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x13u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    if (Ps4GcnCompileDxbcPointGs(builder.Data, builder.Len, &layout, &geometry, &copy_vs))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, geometry.ErrorMsg);
        return -1;
    }
    CHECK(name, (geometry.PgmRsrc2 & ~PS4_GCN_RSRC2_SCRATCH_EN) == PS4_GCN_GS_TABLE_USER_SGPRS << 1 &&
                copy_vs.PgmRsrc2 == 8u);
    for (i = 0u; i < Buffers; ++i)
        CHECK(name, geometry.CbSlots[cb_slots[i]] == cb_slots[i] &&
                    copy_vs.CbSlots[cb_slots[i]] == PS4_GCN_UNUSED_BINDING);
    CHECK(name, geometry.CbSlots[1] == PS4_GCN_UNUSED_BINDING &&
                geometry.SamplerSlots[0] == 0u && geometry.SamplerSlots[5] == 5u &&
                geometry.SrvSlots[0] == 3u && geometry.SrvSlots[1] == 9u &&
                geometry.TextureSrvDims[0] == 3u && geometry.TextureSrvDims[1] == 0u);

    for (i = 0u; i < Buffers; ++i)
        set_buffer_descriptor(&table[cb_offsets[i] / 4u], cb_base + i * sizeof(constants[0]),
                              sizeof(constants[0]));
    table[0x40 / 4] = (uint32_t)(texture_base >> 8);
    table[0x40 / 4 + 1] = (0x0eu << 20) | (7u << 26);
    table[0x40 / 4 + 2] = 3u | (1u << 14);
    table[0x40 / 4 + 3] = 4u | (5u << 3) | (6u << 6) | (7u << 9) | (8u << 28);
    table[0x40 / 4 + 4] = 3u << 13;
    set_buffer_descriptor(&table[0x60 / 4], raw_base, sizeof(raw));
    table[0x140 / 4] = table[0x2b0 / 4] = 2u | (2u << 3) | (2u << 6);

    input[0] = f32_bits(0.625f); /* Texel (2, 1) */
    input[64] = f32_bits(0.75f);
    input[128] = 16u;
    set_buffer_descriptor(ring_desc, input_base, sizeof(input));
    set_buffer_descriptor(ring_desc + 4, output_base, sizeof(output));
    memset(output, 0xff, sizeof(output));
    init_program_vm(&vm, &geometry, 1u);
    Gcn2SemSetSgprs(&vm, 0u, ring_desc, 8u);
    Gcn2SemSetSgprs(&vm, 8u, table_address, 2u);
    vm.Sgprs[10] = gsvs_offset;
    vm.Sgprs[11] = 0x123u; /* Wave ID */
    CHECK(name, !Gcn2SemMapMemory(&vm, input_base, input, sizeof(input), 0) &&
                !Gcn2SemMapMemory(&vm, output_base, output, sizeof(output), 1) &&
                !Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0) &&
                !Gcn2SemMapMemory(&vm, cb_base, constants, sizeof(constants), 0) &&
                !Gcn2SemMapMemory(&vm, raw_base, raw, sizeof(raw), 0) &&
                !Gcn2SemMapMemory(&vm, texture_base, texture, sizeof(texture), 0));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    CHECK(name, vm.M0 == 0x123u && output[0] == UINT32_MAX);
    for (component = 0u; component < 4u; ++component)
    {
        const uint32_t expected[Outputs] = {
            constants[0][4u + component] + constants[4][12u + component],
            constants[2][8u + component],
            f32_bits(texture[6][component]),
            raw[4u + component]
        };
        for (i = 0u; i < Outputs; ++i)
            if (output[gsvs_offset / 4u + i * 4u + component] != expected[i])
            {
                fprintf(stderr, "FAIL [%s]: o%u.%c = %08x, expected %08x\n", name, i,
                        "xyzw"[component], output[gsvs_offset / 4u + i * 4u + component], expected[i]);
                goto done;
            }
    }

    /* A UAV declaration is the FL 11_1 feature this path does not lower. */
    Ps4GcnFreeProgram(&geometry);
    Ps4GcnFreeProgram(&copy_vs);
    sm4_init(&builder, 2u);
    start = sm4_begin(&builder, 0x9du);
    sm5_resource_operand(&builder, 0x1eu, 0u, 0u, 1);
    sm4_end(&builder, start);
    start = sm4_begin(&builder, 0x61u);
    sm4_input_vertex(&builder, 0xf2u, 1u, 0u);
    sm4_push(&builder, PS4_SV_POSITION);
    sm4_end(&builder, start);
    sm4_push(&builder, 0x0100085du);
    sm4_push(&builder, 0x0100085cu);
    sm4_decl_outputs(&builder, 1u);
    sm4_push(&builder, 0x0200005eu);
    sm4_push(&builder, 1u);
    sm4_instruction0(&builder, 0x13u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);
    CHECK(name, Ps4GcnCompileDxbcPointGs(builder.Data, builder.Len, &layout, &geometry, &copy_vs) &&
                !geometry.Code && !copy_vs.Code);
    result = 0;
done:
    Ps4GcnFreeProgram(&geometry);
    Ps4GcnFreeProgram(&copy_vs);
    return result;
}

/*
 * Table slots of the draw slot layout in ps4_3d_srv_table.h, from the pointer
 * that the stage receives. The offsets are written out here, so that a change
 * of either side of the compiler and KMD contract fails.
 */
static uint32_t
srv_slot_offset(uint32_t stage, uint32_t slot, int dims)
{
    static const uint32_t blocks[6] = {0x1700u, 0x1a00u, 0x2400u, 0u, 0u, 0x1a00u};

    if (slot >= 16u)
        return blocks[stage] + (dims ? 0xe00u + (slot - 16u) * 16u : (slot - 16u) * 32u);
    if (slot >= 8u)
        return stage == 5u ? (dims ? 0x660u + (slot - 8u) * 16u : 0x560u + (slot - 8u) * 32u) :
               (stage == 1u ? 0x300u : 0u) +
               (dims ? 0x460u + (slot - 8u) * 16u : 0x360u + (slot - 8u) * 32u);
    return (stage == 1u ? 0x300u : 0u) + (dims ? 0x180u + slot * 16u : 0x40u + slot * 32u);
}

static int
test_srv_table_slots(void)
{
    enum { Slots = 128, Probes = 4, TableBytes = 0x7300, GsvsOffset = 64 };
    static const uint32_t probes[Probes] = {0u, 15u, 16u, 127u};
    static const uint32_t stages[4] = {0u, 1u, 2u, 5u};
    static const char *const names[4] = {
        "PS SRV slots 0, 15, 16 and 127", "VS SRV slots 0, 15, 16 and 127",
        "GS SRV slots 0, 15, 16 and 127", "CS SRV slots 0, 15, 16 and 127"
    };
    const uint64_t table_base = UINT64_C(0x200000000), data_base = UINT64_C(0x3000000);
    const uint64_t input_base = UINT64_C(0x8000000), output_base = UINT64_C(0x9000000);
    static uint32_t table[TableBytes / 4], data[Slots][64];
    static GCN2_SEM_VM vm;
    static SM4_BUF builder;
    uint32_t stage_index, textures, i, component, start;

    for (i = 0u; i < Slots; ++i)
        for (component = 0u; component < 64u; ++component)
            data[i][component] = f32_bits((float)(1000u + i));

    for (stage_index = 0u; stage_index < 4u; ++stage_index)
    for (textures = 0u; textures < 2u; ++textures)
    {
        const char *name = names[stage_index];
        const uint32_t stage = stages[stage_index];
        /* Texel or word in component i of the first, width in the second result. */
        const uint32_t results = textures ? 2u : 1u;
        const uint32_t sgpr = stage == 2u ? 8u : 0u;
        const uint32_t table_address[2] = {(uint32_t)table_base, (uint32_t)(table_base >> 32)};
        PS4_GCN_POINT_GS_LAYOUT layout;
        PS4_GCN_PROGRAM program = {0}, copy_vs = {0};
        uint32_t input[256] = {0}, output[64], descriptor[8], failed;

        sm4_init(&builder, stage);
        if (stage == 5u)
        {
            start = sm4_begin(&builder, 0x9bu);
            for (i = 0u; i < 3u; ++i)
                sm4_push(&builder, 1u);
            sm4_end(&builder, start);
        }
        for (i = 0u; i < Slots; ++i)
        {
            start = sm4_begin(&builder, textures ? 0x58u | (3u << 11) : 0xa1u);
            sm5_resource_operand(&builder, 7u, i, 0u, 1);
            if (textures)
                sm4_push(&builder, 0x5555u);
            sm4_end(&builder, start);
        }
        if (stage == 5u)
        {
            start = sm4_begin(&builder, 0x9du);
            sm5_resource_operand(&builder, 0x1eu, 0u, 0u, 1);
            sm4_end(&builder, start);
        }
        else if (stage == 0u)
            for (i = 0u; i < results; ++i)
            {
                start = sm4_begin(&builder, 0x65u);
                sm4_destination(&builder, 2u, i, 15u);
                sm4_end(&builder, start);
            }
        if (stage == 2u)
        {
            start = sm4_begin(&builder, 0x61u);
            sm4_input_vertex(&builder, 0xf2u, 1u, 0u);
            sm4_push(&builder, PS4_SV_POSITION);
            sm4_end(&builder, start);
        }
        sm4_decl_temps(&builder, 3u);
        if (stage == 2u)
        {
            sm4_push(&builder, 0x0100085du);
            sm4_push(&builder, 0x0100085cu);
        }
        if (stage == 1u || stage == 2u)
            sm4_decl_outputs(&builder, 1u + results);
        if (stage == 2u)
        {
            sm4_push(&builder, 0x0200005eu);
            sm4_push(&builder, 1u);
        }
        for (i = 0u; i < Probes; ++i)
        {
            /* VS and CS fill the base slots from the top. */
            uint32_t logical = (stage == 1u || stage == 5u) && probes[i] < 16u ?
                                   15u - probes[i] : probes[i];
            if (textures)
            {
                start = sm4_begin(&builder, 0x2du); /* ld */
                sm4_destination(&builder, 0u, 0u, 1u << i);
                sm4_immediate4(&builder, 0u, 0u, 0u, 0u);
                sm5_resource_operand(&builder, 7u, logical, 0u, 0);
                sm4_end(&builder, start);
                start = sm4_begin(&builder, 0x3du | (2u << 11)); /* resinfo_uint */
                sm4_destination(&builder, 0u, 1u, 1u << i);
                sm4_immediate_scalar(&builder, 0u);
                sm5_resource_operand(&builder, 7u, logical, 0u, 0);
            }
            else
            {
                start = sm4_begin(&builder, 0xa5u); /* ld_raw */
                sm4_destination(&builder, 0u, 0u, 1u << i);
                sm4_immediate_scalar(&builder, 16u);
                sm5_resource_operand(&builder, 7u, logical, 0u, 0);
            }
            sm4_end(&builder, start);
        }
        if (stage == 1u || stage == 2u)
        {
            start = sm4_begin(&builder, 0x36u);
            sm4_destination(&builder, 2u, 0u, 15u);
            sm4_immediate4(&builder, 0u, 0u, 0u, 0x3f800000u);
            sm4_end(&builder, start);
        }
        for (i = 0u; i < results; ++i)
        {
            if (stage != 5u)
            {
                sm4_mov(&builder, 2u, i + (stage != 0u), 15u, 0u, i, 0xe4u);
                continue;
            }
            start = sm4_begin(&builder, 0xa6u);
            sm5_resource_operand(&builder, 0x1eu, 0u, 15u, 1);
            sm4_immediate_scalar(&builder, i * 16u);
            sm4_source(&builder, 0u, i, 0xe4u);
            sm4_end(&builder, start);
        }
        if (stage == 2u)
            sm4_instruction0(&builder, 0x13u);
        sm4_instruction0(&builder, 0x3eu);
        sm4_finish(&builder);

        if (stage == 2u ? Ps4GcnCompileDxbcPointGs(builder.Data, builder.Len, &layout, &program, &copy_vs) :
                          Ps4GcnCompileDxbc(builder.Data, builder.Len, NULL, 0u, NULL, 0u, NULL, 0u,
                                            0u, &program))
        {
            fprintf(stderr, "FAIL [%s]: %s\n", name, program.ErrorMsg);
            return -1;
        }

        memset(table, 0, sizeof(table));
        for (i = 0u; i < Slots; ++i)
        {
            uint64_t base = data_base + i * sizeof(data[0]);
            uint32_t *entry = &table[srv_slot_offset(stage, i, 0) / 4u];

            if (textures)
            {
                entry[0] = (uint32_t)(base >> 8);
                entry[1] = (0x0eu << 20) | (7u << 26);
                entry[3] = 4u | (5u << 3) | (6u << 6) | (7u << 9); /* No image type, like an unbound slot. */
            }
            else
                set_buffer_descriptor(entry, base, sizeof(data[0]));
            entry = &table[srv_slot_offset(stage, i, 1) / 4u];
            entry[0] = 2000u + i;
            entry[1] = entry[2] = entry[3] = 1u;
        }
        failed = 0u;
        for (i = 0u; i < Slots; ++i)
        {
            uint32_t logical = (stage == 1u || stage == 5u) && i < 16u ? 15u - i : i;
            failed |= program.SrvSlots[i] != logical;
        }

        memset(output, 0xff, sizeof(output));
        init_program_vm(&vm, &program, 1u);
        Gcn2SemSetSgprs(&vm, sgpr, table_address, 2u);
        if (stage == 0u) /* The KMD also passes t0 in user SGPRs. */
            Gcn2SemSetSgprs(&vm, 6u, &table[srv_slot_offset(0u, 0u, 0) / 4u], 8u);
        set_buffer_descriptor(descriptor, input_base, sizeof(input));
        set_buffer_descriptor(descriptor + 4, output_base, sizeof(output));
        if (stage == 2u)
        {
            Gcn2SemSetSgprs(&vm, 0u, descriptor, 8u);
            vm.Sgprs[10] = GsvsOffset;
        }
        else if (stage == 5u)
            Gcn2SemSetSgprs(&vm, 6u, descriptor + 4, 4u);
        failed |= Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0) != 0 ||
                  Gcn2SemMapMemory(&vm, data_base, data, sizeof(data), 0) != 0 ||
                  Gcn2SemMapMemory(&vm, input_base, input, sizeof(input), 0) != 0 ||
                  Gcn2SemMapMemory(&vm, output_base, output, sizeof(output), 1) != 0;
        if (failed || Gcn2SemRun(&vm))
        {
            fprintf(stderr, "FAIL [%s]: slots or memory map %u, %s\n", name, failed, Gcn2SemError(&vm));
            Ps4GcnFreeProgram(&program);
            Ps4GcnFreeProgram(&copy_vs);
            return -1;
        }
        for (i = 0u; i < results * Probes; ++i)
        {
            uint32_t result = i / Probes, probe = probes[i % Probes];
            uint32_t expected = result ? 2000u + probe : f32_bits((float)(1000u + probe));
            uint32_t actual =
                stage == 0u ? vm.Exports[result][0][i % Probes] :
                stage == 1u ? vm.Exports[export_target(&program, 1u + result)][0][i % Probes] :
                stage == 5u ? output[i] : output[GsvsOffset / 4u + Probes + i];

            if (actual != expected)
            {
                fprintf(stderr, "FAIL [%s, %s]: result %u of slot %u is %08x, expected %08x\n", name,
                        textures ? "textures" : "buffers", result, probe, actual, expected);
                failed = 1u;
            }
        }
        Ps4GcnFreeProgram(&program);
        Ps4GcnFreeProgram(&copy_vs);
        if (failed)
            return -1;
    }
    return 0;
}

enum { ProbeEs, ProbeGs, ProbeGsCount = 5, ProbeCopyVs = ProbeGs + ProbeGsCount, ProbePsMrt, ProbePs, ProbePrograms };

static void
sm4_mov_system_scalar(SM4_BUF *builder, uint32_t component, uint32_t type)
{
    uint32_t start = sm4_begin(builder, 0x36u);
    sm4_destination(builder, 0u, 0u, 1u << component);
    sm4_push(builder, type << 12 | 1u);
    sm4_end(builder, start);
}

static void
sm4_mov_immediate(SM4_BUF *builder, uint32_t type, uint32_t index, uint32_t mask, uint32_t value)
{
    uint32_t start = sm4_begin(builder, 0x36u);
    sm4_destination(builder, type, index, mask);
    sm4_immediate_scalar(builder, value);
    sm4_end(builder, start);
}

/* o0 = (SV_VertexID, 0, 0, SV_VertexID ^ 15) */
static void
build_probe_vertex_shader(SM4_BUF *builder)
{
    sm4_init(builder, 1u);
    sm4_destination_declaration(builder, 0x60u, 0u, 1u, 1, PS4_SV_VERTEX_ID);
    sm4_decl_outputs(builder, 1u);
    sm4_mov(builder, 2u, 0u, 1u, 1u, 0u, 0u);
    sm4_mov_immediate(builder, 2u, 0u, 6u, 0u);
    sm4_binary_imm(builder, 0x57u, 2u, 0u, 8u, 1u, 0u, 0u, 15u);
    sm4_instruction0(builder, 0x3eu);
    sm4_finish(builder);
}

/* Each invocation packs its vertex IDs into a flat color. Triangle output emits
 * the strip of rectangle primitive * 2 + instance; line output has 32 instances
 * and emits two vertical line strips in column instance of row primitive. */
static void
build_probe_geometry_shader(SM4_BUF *builder, uint32_t input_vertices, int table, int lines)
{
    const uint32_t input = input_vertices == 4u ? 6u : input_vertices == 6u ? 7u : input_vertices;
    const uint32_t xw = sm4_swizzle(0u, 3u, 0u, 0u) << 4 | 6u;
    uint32_t start, i;

    sm4_init(builder, 2u);
    if (table)
    {
        start = sm4_begin(builder, 0x59u);
        sm4_constant_buffer(builder, 0u, 1u, 0xe4u);
        sm4_end(builder, start);
        start = sm4_begin(builder, 0x59u);
        sm4_constant_buffer(builder, 13u, 2u, 0xe4u);
        sm4_end(builder, start);
        start = sm4_begin(builder, 0x5au);
        sm5_resource_operand(builder, 6u, 0u, 0u, 1);
        sm4_end(builder, start);
        start = sm4_begin(builder, 0x58u | (3u << 11)); /* Texture2D t0 */
        sm5_resource_operand(builder, 7u, 0u, 0u, 1);
        sm4_push(builder, 0x5555u);
        sm4_end(builder, start);
        start = sm4_begin(builder, 0xa1u); /* ByteAddressBuffer t1 */
        sm5_resource_operand(builder, 7u, 1u, 0u, 1);
        sm4_end(builder, start);
    }
    start = sm4_begin(builder, 0x61u);
    sm4_input_vertex(builder, 0xf2u, input_vertices, 0u);
    sm4_push(builder, PS4_SV_POSITION);
    sm4_end(builder, start);
    sm4_push(builder, 0x0200005fu); /* vPrim */
    sm4_push(builder, 0x0000b000u);
    sm4_push(builder, 0x0200005fu); /* vGSInstanceID */
    sm4_push(builder, 0x00025000u);
    sm4_decl_temps(builder, 4u);
    sm4_push(builder, 0x020000ceu);
    sm4_push(builder, lines ? 32u : 2u);
    sm4_push(builder, 0x0100005du | input << 11);
    sm4_push(builder, lines ? 0x0100185cu : 0x0100285cu);
    sm4_decl_outputs(builder, 3u);
    sm4_push(builder, 0x0200005eu);
    sm4_push(builder, 4u);

    /* r0.xy = packed IDs and inverted IDs; r0.zw = primitive and instance */
    for (i = input_vertices; i-- != 0u;)
    {
        if (i != input_vertices - 1u)
            sm4_binary_imm(builder, 0x29u, 0u, 0u, 3u, 0u, 0u, 0xe4u, 4u);
        start = sm4_begin(builder, i != input_vertices - 1u ? 0x1eu : 0x36u);
        sm4_destination(builder, 0u, 0u, 3u);
        if (i != input_vertices - 1u)
            sm4_source(builder, 0u, 0u, 0xe4u);
        sm4_input_vertex(builder, xw, i, 0u);
        sm4_end(builder, start);
    }
    sm4_mov_system_scalar(builder, 2u, 0x0bu);
    sm4_mov_system_scalar(builder, 3u, 0x25u);

    /* r1 = first color */
    sm4_binary_imm(builder, 0x29u, 0u, 1u, 2u, 0u, 0u, 0xaau, 6u);
    sm4_binary(builder, 0x1eu, 0u, 1u, 2u, 0u, 1u, 0x55u, 0u, 0u, 0xffu);
    sm4_mov(builder, 0u, 1u, 5u, 0u, 0u, sm4_swizzle(0u, 0u, 1u, 1u));
    sm4_unary(builder, 0x56u, 0u, 1u, 7u, 0u, 1u, 0xe4u);
    if (table)
    {
        start = sm4_begin(builder, 0x00u); /* r1.w = cb0[0].x + cb13[1].y */
        sm4_destination(builder, 0u, 1u, 8u);
        sm4_constant_buffer(builder, 0u, 0u, 0x00u);
        sm4_constant_buffer(builder, 13u, 1u, 0x55u);
        sm4_end(builder, start);
    }
    else
        sm4_mov_immediate(builder, 0u, 1u, 8u, f32_bits(1.0f));

    if (lines)
    {
        /* r3.xy = pixel centers of the two lines; r3.zw = first and last vertex */
        sm4_unary(builder, 0x56u, 0u, 3u, 1u, 0u, 0u, 0xffu);
        sm4_binary_imm(builder, 0x38u, 0u, 3u, 1u, 0u, 3u, 0u, f32_bits(1.0f / 16.0f));
        sm4_binary_imm(builder, 0x00u, 0u, 3u, 1u, 0u, 3u, 0u, f32_bits(0.5f / 32.0f - 1.0f));
        sm4_binary_imm(builder, 0x00u, 0u, 3u, 2u, 0u, 3u, 0u, f32_bits(1.0f / 32.0f));
        sm4_unary(builder, 0x56u, 0u, 3u, 4u, 0u, 0u, 0xaau);
        sm4_binary_imm(builder, 0x38u, 0u, 3u, 4u, 0u, 3u, 0xaau, f32_bits(-1.0f));
        sm4_binary_imm(builder, 0x00u, 0u, 3u, 4u, 0u, 3u, 0xaau, f32_bits(1.0f - 1.5f / 4.0f));
        sm4_binary_imm(builder, 0x00u, 0u, 3u, 8u, 0u, 3u, 0xaau, f32_bits(-0.5f));
    }
    else
    {
        /* r3.xy = left and right edge */
        sm4_binary_imm(builder, 0x29u, 0u, 3u, 1u, 0u, 0u, 0xaau, 1u);
        sm4_binary(builder, 0x1eu, 0u, 3u, 1u, 0u, 3u, 0u, 0u, 0u, 0xffu);
        sm4_unary(builder, 0x56u, 0u, 3u, 1u, 0u, 3u, 0u);
        sm4_binary_imm(builder, 0x38u, 0u, 3u, 1u, 0u, 3u, 0u, f32_bits(0.25f));
        sm4_binary_imm(builder, 0x00u, 0u, 3u, 1u, 0u, 3u, 0u, f32_bits(-0.9375f));
        sm4_binary_imm(builder, 0x00u, 0u, 3u, 2u, 0u, 3u, 0u, f32_bits(0.125f));
    }

    /* r2 = second color */
    if (table)
    {
        sm4_unary(builder, 0x56u, 0u, 3u, 4u, 0u, 0u, 0xaau);
        sm4_binary_imm(builder, 0x38u, 0u, 3u, 4u, 0u, 3u, 0xaau, f32_bits(0.5f));
        sm4_binary_imm(builder, 0x00u, 0u, 3u, 4u, 0u, 3u, 0xaau, f32_bits(0.25f));
        sm4_mov_immediate(builder, 0u, 3u, 8u, f32_bits(0.5f));
        start = sm4_begin(builder, 0x48u); /* r2.xy = t0.SampleLevel(s0, r3.zw, 0) */
        sm4_destination(builder, 0u, 2u, 3u);
        sm4_source(builder, 0u, 3u, sm4_swizzle(2u, 3u, 2u, 2u));
        sm5_resource_operand(builder, 7u, 0u, 0xe4u, 0);
        sm5_resource_operand(builder, 6u, 0u, 0u, 0);
        sm4_immediate_scalar(builder, 0u);
        sm4_end(builder, start);
        sm4_binary_imm(builder, 0x29u, 0u, 3u, 4u, 0u, 0u, 0xaau, 4u);
        start = sm4_begin(builder, 0xa5u); /* r2.zw = t1.Load4(primitive * 16).zw */
        sm4_destination(builder, 0u, 2u, 12u);
        sm4_source_scalar(builder, 0u, 3u, 2u);
        sm5_resource_operand(builder, 7u, 1u, 0xe4u, 0);
        sm4_end(builder, start);
    }
    else
        sm4_mov(builder, 0u, 2u, 15u, 0u, 1u, sm4_swizzle(3u, 2u, 1u, 0u));

    for (i = 0u; i < 4u; ++i)
    {
        if (lines)
        {
            sm4_mov(builder, 2u, 0u, 1u, 0u, 3u, i & 2u ? 0x55u : 0u);
            sm4_mov(builder, 2u, 0u, 2u, 0u, 3u, i & 1u ? 0xffu : 0xaau);
        }
        else
        {
            sm4_mov(builder, 2u, 0u, 1u, 0u, 3u, i & 1u ? 0x55u : 0u);
            sm4_mov_immediate(builder, 2u, 0u, 2u, f32_bits(i & 2u ? -0.5f : 0.5f));
        }
        sm4_mov_immediate(builder, 2u, 0u, 4u, f32_bits(0.5f));
        sm4_mov_immediate(builder, 2u, 0u, 8u, f32_bits(1.0f));
        sm4_mov(builder, 2u, 1u, 15u, 0u, 1u, 0xe4u);
        sm4_mov(builder, 2u, 2u, 15u, 0u, 2u, 0xe4u);
        sm4_instruction0(builder, 0x13u);
        if (lines && i == 1u)
            sm4_instruction0(builder, 0x09u);
    }
    sm4_instruction0(builder, 0x09u);
    sm4_instruction0(builder, 0x3eu);
    sm4_finish(builder);
}

static void
build_probe_pixel_shader(SM4_BUF *builder)
{
    uint32_t i, start;

    sm4_init(builder, 0u);
    for (i = 0u; i < 2u; ++i)
    {
        start = sm4_begin(builder, 0x62u | (2u << 11));
        sm4_destination(builder, 1u, i + 1u, 15u);
        sm4_end(builder, start);
    }
    for (i = 0u; i < 2u; ++i)
    {
        start = sm4_begin(builder, 0x65u);
        sm4_destination(builder, 2u, i, 15u);
        sm4_end(builder, start);
    }
    for (i = 0u; i < 2u; ++i)
        sm4_mov(builder, 2u, i, 15u, 1u, i + 1u, 0xe4u);
    sm4_instruction0(builder, 0x3eu);
    sm4_finish(builder);
}

/* All GS variants must share one ES and one copy shader. */
static int
compile_geometry_gs_probe(PS4_GCN_PROGRAM *programs, PS4_GCN_POINT_GS_LAYOUT *layouts)
{
    static const uint8_t vertices[ProbeGsCount] = {2u, 3u, 4u, 6u, 3u};
    const char *name = "miniport geometry GS probe fixtures";
    PS4_GCN_PROGRAM es, copy_vs;
    static SM4_BUF builder;
    uint32_t i;

    for (i = 0u; i < ProbeGsCount; ++i)
    {
        build_probe_geometry_shader(&builder, vertices[i], i == 0u || i == 2u, i == 4u);
        if (Ps4GcnCompileDxbcPointGs(builder.Data, builder.Len, &layouts[i],
                                     &programs[ProbeGs + i], &copy_vs))
        {
            fprintf(stderr, "FAIL [%s]: GS %u: %s\n", name, i, programs[ProbeGs + i].ErrorMsg);
            return -1;
        }
        CHECK(name, layouts[i].InputVertices == vertices[i] && layouts[i].MaxVertices == 4u &&
                    layouts[i].Instances == (i == 4u ? 32u : 2u) &&
                    layouts[i].OutputPrimitive == (i == 4u ? 1u : 2u) &&
                    !layouts[i].OutputFlags);
        build_probe_vertex_shader(&builder);
        if (Ps4GcnCompileDxbcPointEs(builder.Data, builder.Len, NULL, 0u, 0u, &layouts[i],
                                     PS4_GCN_VS_SO_DESC_OFFSET, &es))
        {
            fprintf(stderr, "FAIL [%s]: ES: %s\n", name, es.ErrorMsg);
            return -1;
        }
        if (!i)
        {
            programs[ProbeEs] = es;
            programs[ProbeCopyVs] = copy_vs;
            continue;
        }
        CHECK(name, es.CodeBytes == programs[ProbeEs].CodeBytes &&
                    !memcmp(es.Code, programs[ProbeEs].Code, es.CodeBytes) &&
                    es.PgmRsrc1 == programs[ProbeEs].PgmRsrc1 &&
                    es.PgmRsrc2 == programs[ProbeEs].PgmRsrc2 &&
                    copy_vs.CodeBytes == programs[ProbeCopyVs].CodeBytes &&
                    !memcmp(copy_vs.Code, programs[ProbeCopyVs].Code, copy_vs.CodeBytes) &&
                    copy_vs.PgmRsrc1 == programs[ProbeCopyVs].PgmRsrc1 &&
                    copy_vs.PgmRsrc2 == programs[ProbeCopyVs].PgmRsrc2 &&
                    layouts[i].EsItemDwords == layouts[0].EsItemDwords &&
                    layouts[i].GsVertexDwords == layouts[0].GsVertexDwords);
        Ps4GcnFreeProgram(&es);
        Ps4GcnFreeProgram(&copy_vs);
    }
    build_probe_pixel_shader(&builder);
    for (i = ProbePsMrt; i <= ProbePs; ++i)
    {
        if (Ps4GcnCompileDxbc(builder.Data, builder.Len, NULL, 0u, NULL, 0u, NULL, 0u,
                              i == ProbePs ? PS4_GCN_COMPILE_MRT0_ONLY :
                              PS4_GCN_COMPILE_MRT | 3u << PS4_GCN_COMPILE_MRT_SHIFT, &programs[i]))
        {
            fprintf(stderr, "FAIL [%s]: PS: %s\n", name, programs[i].ErrorMsg);
            return -1;
        }
        CHECK(name, programs[i].ParamCount == 2u && programs[ProbeCopyVs].ParamCount == 2u &&
                    programs[i].ParamRegMap[0] == programs[ProbeCopyVs].ParamRegMap[0] &&
                    programs[i].ParamRegMap[1] == programs[ProbeCopyVs].ParamRegMap[1]);
    }
    return 0;
}

static const char *const g_ProbeNames[ProbePrograms] = {
    "Es", "GsLine", "GsTriangle", "GsLineAdj", "GsTriangleAdj", "GsLines32",
    "CopyVs", "PsMrt", "Ps"
};

/* Prints drivers/gpu/ps4gpu/ps4_gfx7_geometry_gs_probe_shaders.h. */
static int
emit_geometry_gs_probe(void)
{
    static PS4_GCN_PROGRAM programs[ProbePrograms];
    PS4_GCN_POINT_GS_LAYOUT layouts[ProbeGsCount];
    uint32_t i, j;

    if (compile_geometry_gs_probe(programs, layouts))
        return 1;
    printf("/*\n"
           " * PROJECT:     LiberNT PS4 GPU miniport\n"
           " * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)\n"
           " * PURPOSE:     DXBC-compiled CIK stages of the private geometry shader probe\n"
           " */\n\n"
           "/* Generated by ps4d3d11_gcn2_semantics_test --emit-geometry-gs-probe; the\n"
           " * same test compares every array with the current compiler output. */\n\n"
           "#pragma once\n\n"
           "#define PS4_GS_PROBE_PRIMITIVES     2UL\n"
           "#define PS4_GS_PROBE_MAX_VERTICES   4UL\n"
           "#define PS4_GS_PROBE_ES_ITEM_DWORDS %uUL\n"
           "#define PS4_GS_PROBE_VERTEX_DWORDS  %uUL\n"
           "#define PS4_GS_PROBE_PS_INPUT_ENA   0x%xUL\n",
           layouts[0].EsItemDwords, layouts[0].GsVertexDwords, programs[ProbePs].PsInputEna);
    for (i = 0u; i < ProbePrograms; ++i)
    {
        printf("\nstatic const ULONG Ps4GsProbe%sCode[] =\n{", g_ProbeNames[i]);
        for (j = 0u; j < programs[i].CodeDwords; ++j)
            printf("%s0x%08xUL,", j % 6u ? " " : "\n    ", programs[i].Code[j]);
        printf("\n};\n");
    }
    printf("\ntypedef struct _PS4_GS_PROBE_SHADER\n{\n"
           "    const ULONG *Code;\n"
           "    ULONG Bytes, Rsrc1, Rsrc2;\n"
           "    /* Geometry shaders only. */\n"
           "    ULONG InputVertices, UsesTable, Instances, OutputPrimitive;\n"
           "} PS4_GS_PROBE_SHADER;\n\n"
           "static const PS4_GS_PROBE_SHADER Ps4GsProbeShaders[] =\n{\n");
    for (i = 0u; i < ProbePrograms; ++i)
    {
        /* The geometry shaders come first so that a case can index them. */
        const uint32_t k = i < ProbeGsCount ? ProbeGs + i : i == ProbeGsCount ? (uint32_t)ProbeEs : i;
        printf("    {Ps4GsProbe%sCode, sizeof(Ps4GsProbe%sCode), 0x%08xUL, 0x%08xUL",
               g_ProbeNames[k], g_ProbeNames[k], programs[k].PgmRsrc1, programs[k].PgmRsrc2);
        if (i < ProbeGsCount)
            printf(",\n        %uUL, %uUL, %uUL, %uUL},\n", layouts[i].InputVertices,
                   ((programs[k].PgmRsrc2 >> 1) & 31u) == PS4_GCN_GS_TABLE_USER_SGPRS,
                   layouts[i].Instances, layouts[i].OutputPrimitive);
        else
            printf(", 0UL, 0UL, 0UL, 0UL},\n");
    }
    printf("};\n\n"
           "#define PS4_GS_PROBE_ES      %uUL\n"
           "#define PS4_GS_PROBE_COPY_VS %uUL\n"
           "#define PS4_GS_PROBE_PS_MRT  %uUL\n"
           "#define PS4_GS_PROBE_PS      %uUL\n",
           ProbeGsCount, ProbeCopyVs, ProbePsMrt, ProbePs);
    for (i = 0u; i < ProbePrograms; ++i)
        Ps4GcnFreeProgram(&programs[i]);
    return 0;
}

static int
test_geometry_gs_probe_fixture(void)
{
    const char *name = "miniport geometry GS probe fixtures";
    const uint64_t esgs_base = UINT64_C(0x8000000), gsvs_base = UINT64_C(0x9000000);
    const uint64_t table_base = UINT64_C(0x200000000), data_base = UINT64_C(0x3000000);
    static PS4_GCN_PROGRAM programs[ProbePrograms];
    static uint32_t esgs[256], gsvs[64], data[PS4_GS_PROBE_DATA_BYTES / 4u], table[0x4e0 / 4];
    static GCN2_SEM_VM vm;
    PS4_GCN_POINT_GS_LAYOUT layouts[ProbeGsCount];
    uint32_t address[2] = {(uint32_t)table_base, (uint32_t)(table_base >> 32)};
    uint32_t i, which, primitive, instance, vertex, channel;

    if (compile_geometry_gs_probe(programs, layouts))
        return -1;
    CHECK(name, ARRAY_SIZE(Ps4GsProbeShaders) == ProbePrograms &&
                layouts[0].EsItemDwords == PS4_GS_PROBE_ES_ITEM_DWORDS &&
                layouts[0].GsVertexDwords == PS4_GS_PROBE_VERTEX_DWORDS &&
                layouts[0].MaxVertices == PS4_GS_PROBE_MAX_VERTICES &&
                programs[ProbePs].PsInputEna == PS4_GS_PROBE_PS_INPUT_ENA &&
                programs[ProbePsMrt].PsInputEna == PS4_GS_PROBE_PS_INPUT_ENA);
    for (i = 0u; i < ProbePrograms; ++i)
    {
        const PS4_GCN_PROGRAM *program = &programs[i < ProbeGsCount ? ProbeGs + i :
                                                   i == ProbeGsCount ? (uint32_t)ProbeEs : i];
        const PS4_GS_PROBE_SHADER *shader = &Ps4GsProbeShaders[i];

        /* Regenerate the header with --emit-geometry-gs-probe if this fails. */
        CHECK(name, shader->Bytes == program->CodeBytes &&
                    !memcmp(shader->Code, program->Code, program->CodeBytes) &&
                    shader->Rsrc1 == program->PgmRsrc1 && shader->Rsrc2 == program->PgmRsrc2);
        if (i < ProbeGsCount)
            CHECK(name, shader->InputVertices == layouts[i].InputVertices &&
                        shader->Instances == layouts[i].Instances &&
                        shader->OutputPrimitive == layouts[i].OutputPrimitive &&
                        shader->UsesTable == (((shader->Rsrc2 >> 1) & 31u) == PS4_GCN_GS_TABLE_USER_SGPRS) &&
                        shader->UsesTable == (program->CbSlots[13] == 13u && program->SrvSlots[0] == 0u &&
                                              program->SrvSlots[1] == 1u && program->SamplerSlots[0] == 0u));
    }

    for (i = 0u; i < ARRAY_SIZE(data); ++i)
        data[i] = Ps4GsProbeData(i * 4u);
    set_buffer_descriptor(&table[0], data_base + PS4_GS_PROBE_CB0_OFFSET, 16u);
    set_buffer_descriptor(&table[0x290 / 4], data_base + PS4_GS_PROBE_CB13_OFFSET, 32u);
    table[0x40 / 4] = (uint32_t)((data_base + PS4_GS_PROBE_TEXTURE_OFFSET) >> 8);
    table[0x40 / 4 + 1] = (0x0eu << 20) | (7u << 26);
    table[0x40 / 4 + 2] = 1u;
    table[0x40 / 4 + 3] = 4u | (5u << 3) | (6u << 6) | (7u << 9) | (8u << 28);
    table[0x40 / 4 + 4] = 1u << 13;
    set_buffer_descriptor(&table[0x60 / 4], data_base + PS4_GS_PROBE_RAW_OFFSET, 32u);
    table[0x140 / 4] = 2u | (2u << 3) | (2u << 6);

    for (which = 0u; which < ARRAY_SIZE(Ps4GsProbeCases); ++which)
        for (i = 0u; i < PS4_GS_PROBE_PRIMITIVES *
                         Ps4GsProbeShaders[Ps4GsProbeCases[which].Shader].Instances; ++i)
        {
            const PS4_GS_PROBE_CASE *test = &Ps4GsProbeCases[which];
            const PS4_GS_PROBE_SHADER *shader = &Ps4GsProbeShaders[test->Shader];
            const int lines = shader->OutputPrimitive == 1u;
            static const uint32_t offset_vgprs[6] = {0u, 1u, 3u, 4u, 5u, 6u};
            uint32_t desc[8], es_table[(PS4_GCN_VS_SO_DESC_OFFSET + 16u) / 4u] = {0};

            CHECK(name, Ps4WddmGeometryGsTopologyValid(shader->InputVertices, test->Topology));
            primitive = i / shader->Instances;
            instance = i % shader->Instances;
            memset(gsvs, 0xff, sizeof(gsvs));
            Gcn2SemInit(&vm, shader->Code, shader->Bytes / 4u, 1u);
            for (vertex = 0u; vertex < shader->InputVertices; ++vertex)
            {
                static GCN2_SEM_VM es;
                uint32_t item[4];
                CHECK(name, test->Vertices[primitive][vertex] < test->VertexCount);
                set_buffer_descriptor(&es_table[PS4_GCN_VS_SO_DESC_OFFSET / 4u], esgs_base, sizeof(item));
                Gcn2SemInit(&es, Ps4GsProbeEsCode, ARRAY_SIZE(Ps4GsProbeEsCode), 1u);
                Gcn2SemSetSgprs(&es, 0u, address, 2u);
                Gcn2SemSetLaneVgpr(&es, 0u, 0u, test->Vertices[primitive][vertex]);
                CHECK(name, !Gcn2SemMapMemory(&es, table_base, es_table, sizeof(es_table), 0) &&
                            !Gcn2SemMapMemory(&es, esgs_base, item, sizeof(item), 1));
                if (Gcn2SemRun(&es))
                {
                    fprintf(stderr, "FAIL [%s] ES: %s\n", name, Gcn2SemError(&es));
                    return -1;
                }
                for (channel = 0u; channel < 4u; ++channel)
                    esgs[vertex + channel * 64u] = item[channel];
                Gcn2SemSetLaneVgpr(&vm, offset_vgprs[vertex], 0u, vertex);
            }
            Gcn2SemSetLaneVgpr(&vm, 2u, 0u, primitive);
            Gcn2SemSetLaneVgpr(&vm, 7u, 0u, instance);
            set_buffer_descriptor(desc, esgs_base, sizeof(esgs));
            set_buffer_descriptor(desc + 4, gsvs_base, sizeof(gsvs));
            Gcn2SemSetSgprs(&vm, 0u, desc, 8u);
            if (shader->UsesTable)
                Gcn2SemSetSgprs(&vm, 8u, address, 2u);
            CHECK(name, !Gcn2SemMapMemory(&vm, esgs_base, esgs, sizeof(esgs), 0) &&
                        !Gcn2SemMapMemory(&vm, gsvs_base, gsvs, sizeof(gsvs), 1) &&
                        !Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0) &&
                        !Gcn2SemMapMemory(&vm, data_base, data, sizeof(data), 0));
            if (Gcn2SemRun(&vm))
            {
                fprintf(stderr, "FAIL [%s] case %u: %s\n", name, which, Gcn2SemError(&vm));
                return -1;
            }
            /* Four emits, one cut per strip and the end message. */
            CHECK(name, vm.MessageCount == (lines ? 7u : 6u) && (!lines || vm.Messages[2] == 0x12u));
            for (vertex = 0u; vertex < 4u; ++vertex)
            {
                const uint32_t left = lines ? instance * 2u : i * 8u + 2u, right = left + 4u;
                const uint32_t top = lines ? primitive * 4u + 1u : 2u;
                float x, y;

                /* The strip must cover exactly the rectangle the miniport expects. */
                memcpy(&x, &gsvs[vertex], sizeof(x));
                memcpy(&y, &gsvs[4u + vertex], sizeof(y));
                x = (x + 1.0f) * (float)PS4_GS_PROBE_WIDTH * 0.5f;
                y = (1.0f - y) * (float)PS4_GS_PROBE_HEIGHT * 0.5f;
                if (lines)
                {
                    /* Pixel center to pixel center, two rows down. */
                    CHECK(name, x == (float)(left + vertex / 2u) + 0.5f &&
                                y == (float)(top + (vertex & 1u) * 2u) + 0.5f);
                    CHECK(name, Ps4GsProbeExpected(test, 0u, left, top - 1u, 0u) == PS4_GS_PROBE_GUARD &&
                                Ps4GsProbeExpected(test, 0u, left, top + 2u, 0u) == PS4_GS_PROBE_GUARD &&
                                Ps4GsProbeExpected(test, 0u, left + 1u, top + 1u, 1u) ==
                                    Ps4GsProbeExpected(test, 0u, left, top, 1u));
                }
                else
                {
                    CHECK(name, x == (float)(vertex & 1u ? right : left) && y == (vertex & 2u ? 6.0f : 2.0f));
                    CHECK(name, Ps4GsProbeExpected(test, 0u, left - 1u, 2u, 0u) == PS4_GS_PROBE_GUARD &&
                                Ps4GsProbeExpected(test, 0u, right, 5u, 0u) == PS4_GS_PROBE_GUARD &&
                                Ps4GsProbeExpected(test, 0u, left, 6u, 0u) == PS4_GS_PROBE_GUARD);
                }
                for (channel = 0u; channel < 8u; ++channel)
                {
                    const uint32_t expected = channel < 4u ?
                        Ps4GsProbeExpected(test, 0u, left, top, channel) :
                        Ps4GsProbeColor(test, primitive, instance, 1u, channel - 4u);
                    if (gsvs[(4u + channel) * 4u + vertex] != expected)
                    {
                        fprintf(stderr, "FAIL [%s] case %u invocation %u vertex %u color %u: %08x != %08x\n",
                                name, which, i, vertex, channel, gsvs[(4u + channel) * 4u + vertex], expected);
                        return -1;
                    }
                }
            }
        }
    for (i = 0u; i < ProbePrograms; ++i)
        Ps4GcnFreeProgram(&programs[i]);
    return 0;
}

/* o1 = SV_VertexID + (0x100, 0x200, 0x300, 0x400), one component per buffer. The
 * offsets come from the shader or from cb0[0]. */
static int
compile_so_slots_probe(PS4_GCN_PROGRAM *program, int constants)
{
    static const PS4_GCN_SO_ENTRY entries[] = {
        {0u, 0u, 1u, 1u},
        {0u, 1u, PS4_GCN_SO_GAP_REGISTER, 1u}, {0u, 1u, 1u, 2u},
        {0u, 2u, 1u, 4u},
        {0u, 3u, PS4_GCN_SO_GAP_REGISTER, 3u}, {0u, 3u, 1u, 8u}
    };
    static const uint32_t strides[4] = {4u, 8u, 12u, 20u};
    SM4_BUF builder;
    uint32_t start;

    sm4_init(&builder, 1u);
    if (constants)
    {
        start = sm4_begin(&builder, 0x59u);
        sm4_constant_buffer(&builder, 0u, 1u, 0xe4u);
        sm4_end(&builder, start);
    }
    sm4_destination_declaration(&builder, 0x60u, 0u, 1u, 1, PS4_SV_VERTEX_ID);
    sm4_decl_outputs(&builder, 2u);
    sm4_mov_immediate(&builder, 2u, 0u, 15u, f32_bits(1.0f));
    start = sm4_begin(&builder, 0x1eu);
    sm4_destination(&builder, 2u, 1u, 15u);
    sm4_source(&builder, 1u, 0u, 0u);
    if (constants)
        sm4_constant_buffer(&builder, 0u, 0u, 0xe4u);
    else
        sm4_immediate4(&builder, 0x100u, 0x200u, 0x300u, 0x400u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);
    return Ps4GcnCompileDxbcVsSoSlots(builder.Data, builder.Len, NULL, 0u, NULL, 0u, NULL, 0u,
                                      entries, ARRAY_SIZE(entries), strides, 4u, program);
}

/* Prints drivers/gpu/ps4gpu/ps4_gfx7_so_slots_probe_shader.h. */
static int
emit_so_slots_probe(void)
{
    PS4_GCN_PROGRAM program = {0};
    uint32_t i;

    if (compile_so_slots_probe(&program, 0))
        return 1;
    printf("/*\n"
           " * PROJECT:     LiberNT PS4 GPU miniport\n"
           " * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)\n"
           " * PURPOSE:     DXBC-compiled vertex shader of the four-buffer stream-output probe\n"
           " */\n\n"
           "/* Generated by ps4d3d11_gcn2_semantics_test --emit-so-slots-probe; the same\n"
           " * test compares the array with the current compiler output. */\n\n"
           "#pragma once\n\n"
           "#define PS4_SO_SLOTS_PROBE_RSRC1 0x%08xUL\n"
           "#define PS4_SO_SLOTS_PROBE_RSRC2 0x%08xUL\n"
           "#define PS4_SO_SLOTS_PROBE_PARAM_COUNT %uUL\n\n"
           "static const ULONG Ps4SoSlotsProbeVsCode[] =\n{",
           program.PgmRsrc1, program.PgmRsrc2, program.ParamCount);
    for (i = 0u; i < program.CodeDwords; ++i)
        printf("%s0x%08xUL,", i % 6u ? " " : "\n    ", program.Code[i]);
    printf("\n};\n");
    Ps4GcnFreeProgram(&program);
    return 0;
}

/* Supplies what VGT provides for each draw and applies the shader's stores. */
static int
run_so_slots_probe(int constants)
{
    const char *name = constants ? "four-buffer stream output with constants" :
                                   "miniport four-buffer stream-output probe fixture";
    const uint64_t constant_base = UINT64_C(0x5000000);
    uint32_t values[4] = {0x100u, 0x200u, 0x300u, 0x400u}, constant_buffer[4];
    const uint64_t table_base = UINT64_C(0x200000000), data_base = UINT64_C(0x3000000);
    static uint32_t data[4][PS4_SO_SLOTS_PROBE_REGION_DWORDS];
    static GCN2_SEM_VM vm;
    uint32_t table[(PS4_GCN_VS_SO_SLOTS_DESC_OFFSET + 64u) / 4u] = {0};
    uint32_t address[2] = {(uint32_t)table_base, (uint32_t)(table_base >> 32)};
    PS4_GCN_PROGRAM program = {0};
    uint32_t i, buffer, dword, first;

    if (compile_so_slots_probe(&program, constants))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, program.ErrorMsg);
        return -1;
    }
    /* Regenerate the header with --emit-so-slots-probe if this fails. */
    CHECK(name, constants || (sizeof(Ps4SoSlotsProbeVsCode) == program.CodeBytes &&
                !memcmp(Ps4SoSlotsProbeVsCode, program.Code, program.CodeBytes) &&
                program.PgmRsrc1 == PS4_SO_SLOTS_PROBE_RSRC1 &&
                program.PgmRsrc2 == PS4_SO_SLOTS_PROBE_RSRC2 &&
                program.ParamCount == PS4_SO_SLOTS_PROBE_PARAM_COUNT));
    set_buffer_descriptor(constant_buffer, constant_base, sizeof(values));
    for (i = 0u; i < ARRAY_SIZE(Ps4SoSlotsProbeCases); ++i)
    {
        const PS4_SO_SLOTS_PROBE_CASE *test = &Ps4SoSlotsProbeCases[i];

        first = test->Append ? test[-1].Written : 0u;
        if (!test->Append)
            memset(data, 0xa5, sizeof(data));
        /* Lanes past the granted count carry real vertices that must not be stored. */
        init_program_vm(&vm, &program, 0xffu);
        Gcn2SemSetSgprs(&vm, 0u, address, 2u);
        Gcn2SemSetSgprs(&vm, 2u, constant_buffer, 4u);
        CHECK(name, !Gcn2SemMapMemory(&vm, constant_base, values, sizeof(values), 0));
        vm.Sgprs[16] = (test->Written - first) << 16;
        vm.Sgprs[17] = first;
        CHECK(name, !Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0));
        for (buffer = 0u; buffer < 4u; ++buffer)
        {
            const uint64_t base = data_base + buffer * 0x1000u;
            CHECK(name, (test->StartDwords[buffer] + test->Written * Ps4SoSlotsProbeStride[buffer]) <=
                        test->SizeDwords[buffer] &&
                        test->SizeDwords[buffer] < PS4_SO_SLOTS_PROBE_REGION_DWORDS);
            set_buffer_descriptor(&table[(PS4_GCN_VS_SO_SLOTS_DESC_OFFSET + buffer * 16u) / 4u],
                                  base, test->SizeDwords[buffer] * 4u);
            vm.Sgprs[18u + buffer] = test->StartDwords[buffer];
            CHECK(name, !Gcn2SemMapMemory(&vm, base, data[buffer], sizeof(data[buffer]), 1));
        }
        for (dword = 0u; dword < 8u; ++dword)
            Gcn2SemSetLaneVgpr(&vm, 0u, dword, first + dword < test->Written ?
                               test->Vertices[first + dword] : 9u);
        if (Gcn2SemRun(&vm))
        {
            fprintf(stderr, "FAIL [%s] case %u: %s\n", name, i, Gcn2SemError(&vm));
            return -1;
        }
        for (buffer = 0u; buffer < 4u; ++buffer)
            for (dword = 0u; dword < PS4_SO_SLOTS_PROBE_REGION_DWORDS; ++dword)
                CHECK(name, data[buffer][dword] == Ps4SoSlotsProbeExpected(test, buffer, dword));
    }
    Ps4GcnFreeProgram(&program);
    return 0;
}

static int
test_so_slots_probe_fixture(void)
{
    return run_so_slots_probe(0) || run_so_slots_probe(1) ? -1 : 0;
}

enum { GsSoProbeGs, GsSoProbeCopyVs0, GsSoProbeCopyVs1, GsSoProbeVs, GsSoProbePrograms };

static void
sm5_stream_operand(SM4_BUF *builder, uint32_t opcode, uint32_t stream)
{
    uint32_t start = sm4_begin(builder, opcode);
    sm4_push(builder, 0x00110000u);
    sm4_push(builder, stream);
    sm4_end(builder, start);
}

/* Colors and position of vertex emit in stream 0 or 1. */
static void
sm5_gs_so_probe_vertex(SM4_BUF *builder, uint32_t stream, uint32_t emit)
{
    sm4_binary_imm(builder, 0x1eu, 0u, 2u, 15u, 0u, 1u, 0xe4u, 256u * stream + 128u * emit);
    sm4_unary(builder, 0x56u, 2u, 1u, 15u, 0u, 2u, 0xe4u);
    sm4_unary(builder, 0x56u, 2u, 2u, 15u, 0u, 2u, 0x1bu);
    sm4_binary_imm(builder, 0x00u, 2u, 0u, 1u, 0u, 0u, 0x55u, f32_bits((float)emit / 32.0f));
    sm4_mov_immediate(builder, 2u, 0u, 2u, f32_bits(stream ? 0.125f : 0.625f));
    sm4_mov_immediate(builder, 2u, 0u, 4u, f32_bits(0.5f));
    sm4_mov_immediate(builder, 2u, 0u, 8u, f32_bits(1.0f));
}

/* r0.x = V, r0.y = x of the first pixel; r1 = the common color part */
static void
sm5_gs_so_probe_inputs(SM4_BUF *builder)
{
    uint32_t start;

    sm4_unary(builder, 0x56u, 0u, 0u, 2u, 0u, 0u, 0u);
    sm4_binary_imm(builder, 0x38u, 0u, 0u, 2u, 0u, 0u, 0x55u, f32_bits(1.0f / 16.0f));
    sm4_binary_imm(builder, 0x00u, 0u, 0u, 2u, 0u, 0u, 0x55u, f32_bits(1.0f / 64.0f - 1.0f));
    start = sm4_begin(builder, 0x1eu);
    sm4_destination(builder, 0u, 1u, 15u);
    sm4_source(builder, 0u, 0u, 0u);
    sm4_immediate4(builder, 16u, 32u, 48u, 64u);
    sm4_end(builder, start);
}

/* Stream 0 of the geometry shader, one vertex per SV_VertexID. */
static void
build_gs_so_probe_vertex_shader(SM4_BUF *builder)
{
    sm4_init(builder, 1u);
    sm4_destination_declaration(builder, 0x60u, 0u, 1u, 1, PS4_SV_VERTEX_ID);
    sm4_decl_temps(builder, 3u);
    sm4_decl_outputs(builder, 3u);
    sm4_mov(builder, 0u, 0u, 1u, 1u, 0u, 0u);
    sm5_gs_so_probe_inputs(builder);
    sm5_gs_so_probe_vertex(builder, 0u, 0u);
    sm4_instruction0(builder, 0x3eu);
    sm4_finish(builder);
}

static void
build_gs_so_probe(SM4_BUF *builder, int dynamic)
{
    static const uint32_t streams[3] = {0u, 1u, 3u};
    uint32_t start, i;

    sm4_init(builder, 2u);
    start = sm4_begin(builder, 0x61u);
    sm4_input_vertex(builder, 0xf2u, 1u, 0u);
    sm4_push(builder, PS4_SV_POSITION);
    sm4_end(builder, start);
    sm4_decl_temps(builder, 3u);
    sm4_push(builder, 0x0100085du);
    for (i = 0u; i < 3u; ++i)
    {
        sm5_stream_operand(builder, 0x8fu, streams[i]);
        sm4_push(builder, 0x0100085cu);
        if (streams[i] != 3u)
            sm4_decl_outputs(builder, 3u);
        else
            sm4_destination_declaration(builder, 0x65u, 3u, 3u, 0, 0u);
    }
    sm4_push(builder, 0x0200005eu);
    sm4_push(builder, 4u);

    /* r0.zw = V & 1, V ^ 15 */
    start = sm4_begin(builder, 0x36u);
    sm4_destination(builder, 0u, 0u, 9u);
    sm4_input_vertex(builder, 0xe46u, 0u, 0u);
    sm4_end(builder, start);
    sm4_binary_imm(builder, 0x01u, 0u, 0u, 4u, 0u, 0u, 0u, 1u);
    sm5_gs_so_probe_inputs(builder);

    sm5_gs_so_probe_vertex(builder, 0u, 0u);
    sm5_stream_operand(builder, 0x75u, 0u);
    sm5_gs_so_probe_vertex(builder, 1u, 0u);
    sm5_stream_operand(builder, 0x75u, 1u);
    sm4_binary_imm(builder, 0x1eu, 2u, 3u, 1u, 0u, 0u, 0u, 0x500u);
    sm4_mov(builder, 2u, 3u, 2u, 0u, 0u, 0xffu);
    sm5_stream_operand(builder, 0x75u, 3u);
    if (dynamic)
    {
        start = sm4_begin(builder, sm4_token(0x1fu, 0, 1)); /* if_nz r0.z */
        sm4_source_scalar(builder, 0u, 0u, 2u);
        sm4_end(builder, start);
    }
    sm5_gs_so_probe_vertex(builder, 1u, 1u);
    sm5_stream_operand(builder, 0x75u, 1u);
    if (dynamic)
        sm4_instruction0(builder, 0x15u);
    sm4_instruction0(builder, 0x3eu);
    sm4_finish(builder);
}

/* The copy shaders export stream 0 or 1; the GS does not depend on it. */
static int
compile_gs_so_probe(PS4_GCN_PROGRAM *programs, PS4_GCN_POINT_GS_LAYOUT *layout, int dynamic)
{
    static const PS4_GCN_SO_ENTRY entries[] = {
        {0u, 0u, PS4_GCN_SO_GAP_REGISTER, 1u}, {0u, 0u, 1u, 15u},
        {0u, 1u, 2u, 1u}, {1u, 2u, 1u, 3u}, {3u, 3u, 3u, 3u}
    };
    static const uint32_t rasterized[] = {0u, 1u, UINT32_MAX};
    const char *name = "geometry stream-output probe shaders";
    uint32_t strides[4], i;
    PS4_GCN_PROGRAM gs, copy_vs;
    static SM4_BUF builder;

    for (i = 0u; i < 4u; ++i)
        strides[i] = Ps4GsSoProbeStride[i] * 4u;
    build_gs_so_probe(&builder, dynamic);
    for (i = 0u; i < ARRAY_SIZE(rasterized); ++i)
    {
        if (Ps4GcnCompileDxbcGsStreamOutput(builder.Data, builder.Len, entries, ARRAY_SIZE(entries),
                                            strides, 4u, rasterized[i], layout, &gs, &copy_vs))
        {
            fprintf(stderr, "FAIL [%s]: %s\n", name, gs.ErrorMsg);
            return -1;
        }
        CHECK(name, layout->GsVertexDwords == 0x02000c0cu && layout->MaxVertices == 4u &&
                    layout->EsItemDwords == PS4_GS_PROBE_ES_ITEM_DWORDS &&
                    layout->InputVertices == 1u && layout->OutputPrimitive == 0u &&
                    !layout->OutputFlags);
        CHECK(name, Ps4WddmGsCopyVsStreamOutput(copy_vs.PgmRsrc2) == 1 && copy_vs.ParamCount == 2u &&
                    copy_vs.ParamRegMap[0] == 1u && copy_vs.ParamRegMap[1] == 2u);
        if (i < 2u)
            programs[GsSoProbeCopyVs0 + i] = copy_vs;
        else
        {
            CHECK(name, copy_vs.CodeBytes == programs[GsSoProbeCopyVs0].CodeBytes &&
                        !memcmp(copy_vs.Code, programs[GsSoProbeCopyVs0].Code, copy_vs.CodeBytes));
            Ps4GcnFreeProgram(&copy_vs);
        }
        if (!i)
        {
            programs[GsSoProbeGs] = gs;
            continue;
        }
        CHECK(name, gs.CodeBytes == programs[GsSoProbeGs].CodeBytes &&
                    !memcmp(gs.Code, programs[GsSoProbeGs].Code, gs.CodeBytes));
        Ps4GcnFreeProgram(&gs);
    }
    build_gs_so_probe_vertex_shader(&builder);
    if (Ps4GcnCompileDxbcVsSoSlots(builder.Data, builder.Len, NULL, 0u, NULL, 0u, NULL, 0u,
                                   entries, 3u, strides, 4u, &programs[GsSoProbeVs]))
    {
        fprintf(stderr, "FAIL [%s]: VS: %s\n", name, programs[GsSoProbeVs].ErrorMsg);
        return -1;
    }
    CHECK(name, programs[GsSoProbeVs].ParamCount == 2u && programs[GsSoProbeVs].ParamRegMap[0] == 1u);
    return 0;
}

/* Prints drivers/gpu/ps4gpu/ps4_gfx7_gs_so_probe_shaders.h. */
static int
emit_gs_so_probe(void)
{
    static const char *const names[GsSoProbePrograms] = {"Gs", "CopyVs0", "CopyVs1", "Vs"};
    PS4_GCN_PROGRAM programs[GsSoProbePrograms];
    PS4_GCN_POINT_GS_LAYOUT layout;
    uint32_t i, j;

    if (compile_gs_so_probe(programs, &layout, 1))
        return 1;
    printf("/*\n"
           " * PROJECT:     LiberNT PS4 GPU miniport\n"
           " * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)\n"
           " * PURPOSE:     DXBC-compiled CIK stages of the geometry stream-output probe\n"
           " */\n\n"
           "/* Generated by ps4d3d11_gcn2_semantics_test --emit-gs-so-probe; the same test\n"
           " * compares every array with the current compiler output. */\n\n"
           "#pragma once\n\n"
           "#define PS4_GS_SO_PROBE_MAX_VERTICES  %uUL\n"
           "#define PS4_GS_SO_PROBE_VERTEX_DWORDS 0x%08xUL\n",
           layout.MaxVertices, layout.GsVertexDwords);
    for (i = 0u; i < GsSoProbePrograms; ++i)
    {
        printf("\nstatic const ULONG Ps4GsSoProbe%sCode[] =\n{", names[i]);
        for (j = 0u; j < programs[i].CodeDwords; ++j)
            printf("%s0x%08xUL,", j % 6u ? " " : "\n    ", programs[i].Code[j]);
        printf("\n};\n");
    }
    printf("\n/* The GS, the copy shaders that export stream 0 and stream 1, and the VS. */\n"
           "static const struct\n{\n"
           "    const ULONG *Code;\n"
           "    ULONG Bytes, Rsrc1, Rsrc2;\n"
           "} Ps4GsSoProbeShaders[] =\n{\n");
    for (i = 0u; i < GsSoProbePrograms; ++i)
    {
        printf("    {Ps4GsSoProbe%sCode, sizeof(Ps4GsSoProbe%sCode), 0x%08xUL, 0x%08xUL},\n",
               names[i], names[i], programs[i].PgmRsrc1, programs[i].PgmRsrc2);
        Ps4GcnFreeProgram(&programs[i]);
    }
    printf("};\n");
    return 0;
}

/* Runs the GS on six lanes, orders its emits as VGT does and runs the copy
 * shader on the resulting vertices with the SGPRs that VGT would load. */
static int
run_gs_so_probe(const PS4_GCN_PROGRAM *programs, const PS4_GCN_POINT_GS_LAYOUT *layout, int dynamic)
{
    const char *name = "geometry stream output with several streams";
    const uint64_t esgs_base = UINT64_C(0x8000000), gsvs_base = UINT64_C(0x1fffff000);
    const uint64_t table_base = UINT64_C(0x200010000), data_base = UINT64_C(0x3000000);
    enum { Points = PS4_GS_SO_PROBE_POINTS, LaneStep = 11 };
    static uint32_t esgs[256], gsvs[26 * 4 * 64], data[4][PS4_GS_SO_PROBE_REGION_DWORDS];
    static GCN2_SEM_VM vm;
    uint32_t desc[8], table[(PS4_GCN_VS_SO_SLOTS_DESC_OFFSET + 64u) / 4u] = {0};
    uint32_t emits[4][Points] = {{0}}, first[4], i, j, k, s, lane, lanes = 0u, message, point, emit;
    uint64_t exec = 0u;

    for (point = 0u; point < Points; ++point)
    {
        exec |= UINT64_C(1) << (point * LaneStep);
        esgs[point] = point;
        esgs[point + 3u * 64u] = point ^ 15u;
    }
    memset(gsvs, 0xff, sizeof(gsvs));
    init_program_vm(&vm, &programs[GsSoProbeGs], exec);
    set_buffer_descriptor(desc, esgs_base, sizeof(esgs));
    set_buffer_descriptor(desc + 4, gsvs_base, 64u);
    /* The descriptor that Ps4Gfx7BuildGeometryGsRings writes for stream 0. */
    desc[5] |= 1u << 31 | (Ps4WddmGsStreamDwords(layout->GsVertexDwords, 0u) * layout->MaxVertices * 4u) << 16;
    desc[7] |= 1u << 19 | 1u << 21 | 1u << 23;
    Gcn2SemSetSgprs(&vm, 0u, desc, 8u);
    for (point = 0u; point < Points; ++point)
    {
        Gcn2SemSetLaneVgpr(&vm, 0u, point * LaneStep, point);
        Gcn2SemSetLaneVgpr(&vm, 2u, point * LaneStep, point);
    }
    CHECK(name, !Gcn2SemMapMemory(&vm, esgs_base, esgs, sizeof(esgs), 0) &&
                !Gcn2SemMapMemory(&vm, gsvs_base, gsvs, sizeof(gsvs), 1));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s] GS: %s\n", name, Gcn2SemError(&vm));
        return -1;
    }
    CHECK(name, vm.MessageCount == 5u && vm.Messages[4] == 3u);
    for (message = 0u; message < 4u; ++message)
    {
        static const uint32_t expected[4] = {0x022u, 0x122u, 0x322u, 0x122u};
        CHECK(name, vm.Messages[message] == expected[message]);
        for (point = 0u; point < Points; ++point)
            emits[expected[message] >> 8][point] += (vm.MessageExec[message] >> (point * LaneStep)) & 1u;
    }
    for (point = 0u; point < Points; ++point)
        CHECK(name, emits[0][point] == 1u && emits[3][point] == 1u &&
                    emits[1][point] == (dynamic ? 1u + (point & 1u) : 2u));

    for (i = 0u; i < ARRAY_SIZE(Ps4GsSoProbeCases); ++i)
    {
        const PS4_GS_SO_PROBE_CASE *test = &Ps4GsSoProbeCases[i];
        const PS4_GCN_PROGRAM *copy_vs = &programs[test->Vertex ? GsSoProbeVs :
                                                   test->RasterizedStream == 1u ? GsSoProbeCopyVs1 :
                                                   GsSoProbeCopyVs0];
        const uint32_t sgpr = test->Vertex ? 16u : 6u;

        if (!test->Append)
            memset(data, 0xa5, sizeof(data));
        for (k = 0u; k < 4u; ++k)
            CHECK(name, test->StartDwords[k] + test->Written[k] * Ps4GsSoProbeStride[k] <= test->SizeDwords[k] &&
                        test->SizeDwords[k] < PS4_GS_SO_PROBE_REGION_DWORDS);
        for (s = 0u; s < 4u; ++s)
        {
            uint32_t granted = 0u, before = 0u, ring = 0u;
            uint32_t vertices[2u * Points][2];

            first[s] = 0u;
            for (k = 0u; k < 4u; ++k)
                if (Ps4GsSoProbeStream[k] == s && ((test->Buffers >> k) & 1u))
                {
                    first[s] = test->Append ? test[-1].Written[k] : 0u;
                    granted = test->Written[k] - first[s];
                }
            if (s != test->RasterizedStream && !granted)
                continue;
            for (k = 0u; k < s; ++k)
                before += Ps4WddmGsStreamDwords(layout->GsVertexDwords, k);
            ring = Ps4WddmGsStreamDwords(layout->GsVertexDwords, s) * layout->MaxVertices * 4u;

            init_program_vm(&vm, copy_vs, 0u);
            for (lanes = 0u, point = 0u; point < Points; ++point)
                for (emit = 0u; emit < emits[s][point]; ++emit)
                {
                    lane = point * LaneStep;
                    vertices[lanes][0] = point;
                    vertices[lanes][1] = emit;
                    Gcn2SemSetLaneVgpr(&vm, 0u, lanes++, test->Vertex ? point :
                                       (before * layout->MaxVertices * 4u * 64u + emit * 64u +
                                        lane / 16u * ring * 16u + lane % 16u * 4u) / 4u);
                }
            vm.Exec = (UINT64_C(1) << lanes) - 1u;
            set_buffer_descriptor(desc, gsvs_base, sizeof(gsvs));
            Gcn2SemSetSgprs(&vm, 0u, desc, 4u);
            vm.Sgprs[test->Vertex ? 0u : 4u] = (uint32_t)table_base;
            vm.Sgprs[test->Vertex ? 1u : 5u] = (uint32_t)(table_base >> 32);
            vm.Sgprs[sgpr] = s << 24 | granted << 16;
            vm.Sgprs[sgpr + 1u] = first[s];
            CHECK(name, !Gcn2SemMapMemory(&vm, gsvs_base, gsvs, sizeof(gsvs), 0) &&
                        !Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0));
            for (k = 0u; k < 4u; ++k)
            {
                const uint64_t base = data_base + k * 0x1000u;

                set_buffer_descriptor(&table[(PS4_GCN_VS_SO_SLOTS_DESC_OFFSET + k * 16u) / 4u],
                                      base, test->SizeDwords[k] * 4u);
                vm.Sgprs[sgpr + 2u + k] = test->StartDwords[k];
                CHECK(name, !Gcn2SemMapMemory(&vm, base, data[k], sizeof(data[k]), 1));
            }
            if (Gcn2SemRun(&vm))
            {
                fprintf(stderr, "FAIL [%s] case %u stream %u: %s\n", name, i, s, Gcn2SemError(&vm));
                return -1;
            }
            if (s != test->RasterizedStream)
                continue;
            CHECK(name, vm.ExportExec[12] == (UINT64_C(1) << lanes) - 1u);
            for (lane = 0u; lane < lanes; ++lane)
            {
                point = vertices[lane][0];
                emit = vertices[lane][1];
                CHECK(name, (bits_f32(vm.Exports[12][lane][0]) + 1.0f) * 32.0f ==
                                (float)(2u * point + emit) + 0.5f &&
                            (1.0f - bits_f32(vm.Exports[12][lane][1])) * 4.0f == (float)(2u * s) + 1.5f);
                for (j = 0u; j < 4u; ++j)
                    CHECK(name, vm.Exports[32][lane][j] == Ps4GsSoProbeColor(s, emit, point, j) &&
                                vm.Exports[33][lane][j] == Ps4GsSoProbeColor(s, emit, point, 3u - j) &&
                                (!dynamic || vm.Exports[32][lane][j] ==
                                             Ps4GsSoProbePixel(test, 2u * point + emit, 2u * s + 1u, j)));
            }
        }
        /* The expected data describe only the shader with the conditional emit. */
        for (k = 0u; dynamic && k < 4u; ++k)
            for (j = 0u; j < PS4_GS_SO_PROBE_REGION_DWORDS; ++j)
                CHECK(name, data[k][j] == Ps4GsSoProbeExpected(test, k, j));
    }
    return 0;
}

/* The same shader without stream output, when stream 1 is the one that reaches the rasterizer. */
static int
test_gs_raster_stream(void)
{
    enum { Point = 3, Lane = Point * 4 };
    static const char *name = "geometry shader that rasterizes stream 1";
    static const uint32_t expected[4] = {0x122u, 0x022u, 0x322u, 0x022u};
    const uint64_t esgs_base = UINT64_C(0x10000), gsvs_base = UINT64_C(0x20000);
    static uint32_t esgs[64 * 8], gsvs[64 * 256];
    static GCN2_SEM_VM vm;
    static SM4_BUF builder;
    PS4_GCN_POINT_GS_LAYOUT layout;
    PS4_GCN_PROGRAM gs, copy_vs;
    uint32_t desc[8], i, j;

    build_gs_so_probe(&builder, 0);
    CHECK(name, !Ps4GcnCompileDxbcGsRasterStream(builder.Data, builder.Len, 1u, &layout, &gs, &copy_vs));
    CHECK(name, layout.MaxVertices == 4u && layout.OutputFlags == 0u &&
                Ps4WddmGsCopyVsStreamOutput(copy_vs.PgmRsrc2) == 0 && copy_vs.ParamCount == 2u);

    esgs[Point] = Point;
    esgs[Point + 3u * 64u] = Point ^ 15u;
    init_program_vm(&vm, &gs, UINT64_C(1) << Lane);
    set_buffer_descriptor(desc, esgs_base, sizeof(esgs));
    set_buffer_descriptor(desc + 4, gsvs_base, 64u);
    desc[5] |= 1u << 31 | (Ps4WddmGsStreamDwords(layout.GsVertexDwords, 0u) * layout.MaxVertices * 4u) << 16;
    desc[7] |= 1u << 19 | 1u << 21 | 1u << 23;
    Gcn2SemSetSgprs(&vm, 0u, desc, 8u);
    Gcn2SemSetLaneVgpr(&vm, 0u, Lane, Point);
    Gcn2SemSetLaneVgpr(&vm, 2u, Lane, Point);
    CHECK(name, !Gcn2SemMapMemory(&vm, esgs_base, esgs, sizeof(esgs), 0) &&
                !Gcn2SemMapMemory(&vm, gsvs_base, gsvs, sizeof(gsvs), 1) && !Gcn2SemRun(&vm));
    CHECK(name, vm.MessageCount == 5u && vm.Messages[4] == 3u);
    for (i = 0u; i < 4u; ++i)
        CHECK(name, vm.Messages[i] == expected[i]);

    /* Both vertices of stream 1, which starts the ring now. */
    init_program_vm(&vm, &copy_vs, 3u);
    set_buffer_descriptor(desc, gsvs_base, sizeof(gsvs));
    Gcn2SemSetSgprs(&vm, 0u, desc, 4u);
    for (i = 0u; i < 2u; ++i)
        Gcn2SemSetLaneVgpr(&vm, 0u, i, (i * 64u + Lane % 16u * 4u) / 4u);
    CHECK(name, !Gcn2SemMapMemory(&vm, gsvs_base, gsvs, sizeof(gsvs), 0) && !Gcn2SemRun(&vm));
    for (i = 0u; i < 2u; ++i)
        for (j = 0u; j < 4u; ++j)
            CHECK(name, vm.Exports[32][i][j] == Ps4GsSoProbeColor(1u, i, Point, j) &&
                        vm.Exports[33][i][j] == Ps4GsSoProbeColor(1u, i, Point, 3u - j));
    Ps4GcnFreeProgram(&gs);
    Ps4GcnFreeProgram(&copy_vs);
    return 0;
}

static int
test_gs_so_probe_fixture(void)
{
    const char *name = "miniport geometry stream-output probe fixture";
    PS4_GCN_PROGRAM programs[GsSoProbePrograms], es;
    PS4_GCN_POINT_GS_LAYOUT layout;
    static SM4_BUF builder;
    uint32_t i;

    if (compile_gs_so_probe(programs, &layout, 0) || run_gs_so_probe(programs, &layout, 0))
        return -1;
    for (i = 0u; i < GsSoProbePrograms; ++i)
        Ps4GcnFreeProgram(&programs[i]);
    if (compile_gs_so_probe(programs, &layout, 1) || run_gs_so_probe(programs, &layout, 1))
        return -1;
    /* Regenerate the header with --emit-gs-so-probe if this fails. */
    CHECK(name, ARRAY_SIZE(Ps4GsSoProbeShaders) == GsSoProbePrograms &&
                layout.GsVertexDwords == PS4_GS_SO_PROBE_VERTEX_DWORDS &&
                layout.MaxVertices == PS4_GS_SO_PROBE_MAX_VERTICES);
    for (i = 0u; i < GsSoProbePrograms; ++i)
    {
        CHECK(name, Ps4GsSoProbeShaders[i].Bytes == programs[i].CodeBytes &&
                    !memcmp(Ps4GsSoProbeShaders[i].Code, programs[i].Code, programs[i].CodeBytes) &&
                    Ps4GsSoProbeShaders[i].Rsrc1 == programs[i].PgmRsrc1 &&
                    Ps4GsSoProbeShaders[i].Rsrc2 == programs[i].PgmRsrc2);
        Ps4GcnFreeProgram(&programs[i]);
    }
    /* The probe reuses the export shader of the geometry probe. */
    build_probe_vertex_shader(&builder);
    CHECK(name, !Ps4GcnCompileDxbcPointEs(builder.Data, builder.Len, NULL, 0u, 0u, &layout,
                                          PS4_GCN_VS_SO_DESC_OFFSET, &es) &&
                es.CodeBytes == sizeof(Ps4GsProbeEsCode) &&
                !memcmp(es.Code, Ps4GsProbeEsCode, es.CodeBytes));
    Ps4GcnFreeProgram(&es);
    return 0;
}

static int
test_instanced_export_shader(void)
{
    const char *name = "DXBC instanced vertex shader as ES";
    const uint64_t table_base = UINT64_C(0x100000), ring_base = UINT64_C(0x9000000);
    const PS4_GCN_POINT_GS_LAYOUT layout = {
        .InputMask = {0xfu}, .EsItemDwords = 4u, .InputVertices = 1u
    };
    uint32_t table[8] = {0}, ring[4] = {0}, table_address[2] = {(uint32_t)table_base, 0u};
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    static GCN2_SEM_VM vm;
    int result = -1;

    sm4_init(&builder, 1u);
    sm4_destination_declaration(&builder, 0x60u, 0u, 1u, 1, PS4_SV_VERTEX_ID);
    sm4_destination_declaration(&builder, 0x60u, 1u, 1u, 1, PS4_SV_INSTANCE_ID);
    sm4_decl_outputs(&builder, 1u);
    sm4_mov(&builder, 2u, 0u, 3u, 1u, 1u, 0x00u);
    sm4_mov(&builder, 2u, 0u, 12u, 1u, 0u, 0x00u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);
    if (Ps4GcnCompileDxbcPointEs(builder.Data, builder.Len, NULL, 0u, 0u, &layout, 16u, &program))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, program.ErrorMsg);
        return -1;
    }
    CHECK(name, program.Stage == PS4_GCN_STAGE_ES && program.UsesInstanceId);
    set_buffer_descriptor(&table[4], ring_base, sizeof(ring));
    init_program_vm(&vm, &program, 1u);
    Gcn2SemSetSgprs(&vm, 0u, table_address, 2u);
    vm.Sgprs[10] = vm.Sgprs[11] = 100u; /* Draw offsets */
    Gcn2SemSetLaneVgpr(&vm, 0u, 0u, 5u);
    Gcn2SemSetLaneVgpr(&vm, 1u, 0u, 0xdeadu); /* InstanceID / StepRate0 */
    Gcn2SemSetLaneVgpr(&vm, 2u, 0u, 0xdeadu); /* Primitive ID */
    Gcn2SemSetLaneVgpr(&vm, 3u, 0u, 7u);
    CHECK(name, !Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0) &&
                !Gcn2SemMapMemory(&vm, ring_base, ring, sizeof(ring), 1));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    /* SV_InstanceID excludes StartInstanceLocation. */
    CHECK(name, ring[0] == 7u && ring[1] == 7u);
    CHECK(name, ring[2] == ring[3] && ring[2] != 0u && ring[2] != 0xdeadu);
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

/* The GS reads o0.xyzw, o1.xyzw and o2.x. The vertex shader has only o0.xyzw and o1.xy. */
static int
test_export_shader_missing_outputs(void)
{
    const char *name = "DXBC vertex shader as ES without all GS inputs";
    const uint64_t table_base = UINT64_C(0x100000), ring_base = UINT64_C(0x9000000);
    const PS4_GCN_POINT_GS_LAYOUT layout = {
        .InputMask = {0xfu, 0xfu, 0x1u}, .EsItemDwords = 9u, .InputVertices = 1u
    };
    uint32_t table[8] = {0}, ring[10], table_address[2] = {(uint32_t)table_base, 0u}, start, i;
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    static GCN2_SEM_VM vm;
    int result = -1;

    sm4_init(&builder, 1u);
    sm4_destination_declaration(&builder, 0x60u, 0u, 1u, 1, PS4_SV_VERTEX_ID);
    sm4_decl_outputs(&builder, 1u);
    start = sm4_begin(&builder, 0x65u);
    sm4_destination(&builder, 2u, 1u, 3u);
    sm4_end(&builder, start);
    sm4_mov(&builder, 2u, 0u, 15u, 1u, 0u, 0x00u);
    sm4_mov(&builder, 2u, 1u, 3u, 1u, 0u, 0x00u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);
    if (Ps4GcnCompileDxbcPointEs(builder.Data, builder.Len, NULL, 0u, 0u, &layout, 16u, &program))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, program.ErrorMsg);
        return -1;
    }
    memset(ring, 0xcd, sizeof(ring));
    set_buffer_descriptor(&table[4], ring_base, sizeof(ring));
    init_program_vm(&vm, &program, 1u);
    Gcn2SemSetSgprs(&vm, 0u, table_address, 2u);
    Gcn2SemSetLaneVgpr(&vm, 0u, 0u, 5u);
    if (Gcn2SemMapMemory(&vm, table_base, table, sizeof(table), 0) ||
        Gcn2SemMapMemory(&vm, ring_base, ring, sizeof(ring), 1) || Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    for (i = 0u; i < ARRAY_SIZE(ring); ++i)
        if (ring[i] != (i < 6u ? 5u : i < 9u ? 0u : 0xcdcdcdcdu))
        {
            fprintf(stderr, "FAIL [%s]: ring DWORD %u = 0x%08x\n", name, i, ring[i]);
            goto done;
        }
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

static int
test_geometry_shader_system_outputs(void)
{
    const char *name = "DXBC geometry shader layer, viewport and primitive ID outputs";
    enum { Position = 12, Misc, Distance, Param = 32 };
    /* Declaration opcode, register, mask and system value. */
    static const uint32_t outputs[][4] = {
        {0x67u, 0u, 0xfu, PS4_SV_POSITION},
        {0x67u, 1u, 0x1u, PS4_SV_RENDERTARGET_IDX},
        {0x66u, 1u, 0x2u, PS4_SV_PRIMITIVE_ID},
        {0x67u, 1u, 0x8u, PS4_SV_VIEWPORT_IDX},
        {0x67u, 2u, 0x3u, PS4_SV_CLIP_DISTANCE},
        {0x67u, 1u, 0x4u, PS4_SV_VIEWPORT_IDX} /* Duplicate */
    };
    const uint64_t ring_base = UINT64_C(0xa000000);
    static uint32_t ring[256];
    static const PS4_GCN_SO_ENTRY position = {0u, 0u, 0u, 15u};
    static const uint32_t stride = 16u;
    static GCN2_SEM_VM vm;
    uint32_t ring_desc[4], variant, i, start;
    PS4_GCN_POINT_GS_LAYOUT layout;
    PS4_GCN_PROGRAM geometry = {0}, copy_vs = {0};
    int result = -1;

    for (i = 0u; i < ARRAY_SIZE(ring); ++i)
        ring[i] = 0x3f800000u + i / 16u;
    set_buffer_descriptor(ring_desc, ring_base, sizeof(ring));
    /* Everything, layer alone, primitive ID alone, duplicate viewport. */
    for (variant = 0u; variant < 4u; ++variant)
    {
        static const uint32_t used[] = {0x1fu, 0x03u, 0x05u, 0x29u};
        const uint32_t layer = used[variant] & 2u, viewport = used[variant] & 8u;
        const uint32_t distance = used[variant] & 16u;
        SM4_BUF builder;

        sm4_init(&builder, 2u);
        start = sm4_begin(&builder, 0x61u);
        sm4_input_vertex(&builder, 0xf2u, 1u, 0u);
        sm4_push(&builder, PS4_SV_POSITION);
        sm4_end(&builder, start);
        sm4_push(&builder, 0x0100085du);
        sm4_push(&builder, 0x0100085cu);
        for (i = 0u; i < ARRAY_SIZE(outputs); ++i)
            if (used[variant] & (1u << i))
            {
                start = sm4_begin(&builder, outputs[i][0]);
                sm4_destination(&builder, 2u, outputs[i][1], outputs[i][2]);
                sm4_push(&builder, outputs[i][3]);
                sm4_end(&builder, start);
            }
        sm4_push(&builder, 0x0200005eu);
        sm4_push(&builder, 1u);
        sm4_instruction0(&builder, 0x13u);
        sm4_instruction0(&builder, 0x3eu);
        sm4_finish(&builder);

        i = (uint32_t)Ps4GcnCompileDxbcPointGs(builder.Data, builder.Len, &layout, &geometry, &copy_vs);
        if (variant == 3u)
        {
            CHECK(name, i);
            break;
        }
        if (i)
        {
            fprintf(stderr, "FAIL [%s]: %s\n", name, geometry.ErrorMsg);
            return -1;
        }
        CHECK(name, layout.OutputFlags == ((layer ? PS4_GCN_GS_WRITES_LAYER : 0u) |
                                           (viewport ? PS4_GCN_GS_WRITES_VIEWPORT : 0u)));
        init_program_vm(&vm, &copy_vs, 1u);
        Gcn2SemSetSgprs(&vm, 0u, ring_desc, 4u);
        Gcn2SemSetLaneVgpr(&vm, 0u, 0u, 0u);
        CHECK(name, !Gcn2SemMapMemory(&vm, ring_base, ring, sizeof(ring), 0));
        if (Gcn2SemRun(&vm))
        {
            fprintf(stderr, "FAIL [%s] variant %u: %s\n", name, variant, Gcn2SemError(&vm));
            goto done;
        }
        /* Ring items: position 0-3, then the declared o1 components, then o2. */
        CHECK(name, vm.ExportMask[Position] == 0xfu && vm.Exports[Position][0][3] == 0x3f800003u);
        CHECK(name, vm.ExportMask[Misc] == ((layer ? 4u : 0u) | (viewport ? 8u : 0u)));
        if (layer)
            CHECK(name, vm.Exports[Misc][0][2] == 0x3f800004u &&
                        vm.Exports[Param][0][0] == 0x3f800004u);
        if (viewport)
            CHECK(name, vm.Exports[Misc][0][3] == 0x3f800006u &&
                        vm.Exports[Param][0][3] == 0x3f800006u);
        /* Point output culls on distances in the shader but still exports them. */
        CHECK(name, vm.ExportMask[Distance] == (distance ? 3u : 0u));
        if (used[variant] & 4u)
        {
            const uint32_t slot = distance ? 2u : 1u;
            CHECK(name, copy_vs.ParamCount == slot + 1u &&
                        copy_vs.ParamRegMap[slot] == PS4_GCN_PARAM_PRIMITIVE_ID &&
                        vm.ExportMask[Param + slot] == 1u &&
                        vm.Exports[Param + slot][0][0] == (layer ? 0x3f800005u : 0x3f800004u));
        }
        else
            CHECK(name, copy_vs.ParamCount == 1u);
        Ps4GcnFreeProgram(&geometry);
        Ps4GcnFreeProgram(&copy_vs);

        /* One layer: its primitives keep their viewport, the others get the empty one. */
        for (i = 0u; i < 2u; ++i)
        {
            const uint32_t failed = Ps4GcnCompileDxbcGsLayer(builder.Data, builder.Len, 0u,
                                                             i ? 3u : 0x3f800004u, &copy_vs) != 0;

            CHECK(name, failed == !layer);
            if (failed)
                break;
            init_program_vm(&vm, &copy_vs, 1u);
            Gcn2SemSetSgprs(&vm, 0u, ring_desc, 4u);
            Gcn2SemSetLaneVgpr(&vm, 0u, 0u, 0u);
            CHECK(name, !Gcn2SemMapMemory(&vm, ring_base, ring, sizeof(ring), 0));
            if (Gcn2SemRun(&vm))
            {
                fprintf(stderr, "FAIL [%s] one layer %u: %s\n", name, variant, Gcn2SemError(&vm));
                goto done;
            }
            CHECK(name, vm.ExportMask[Position] == 0xfu && vm.ExportMask[Misc] == 8u);
            CHECK(name, vm.Exports[Misc][0][3] == (i ? PS4_GCN_GS_EMPTY_VIEWPORT :
                                                   viewport ? 0x3f800006u : 0u));
            /* The pixel shader can still read the layer. */
            CHECK(name, vm.Exports[Param][0][0] == 0x3f800004u &&
                        vm.ExportMask[Distance] == (distance ? 3u : 0u));
            Ps4GcnFreeProgram(&copy_vs);
        }

        /* A record with stream output has no state for the layer and the viewport. */
        CHECK(name, !Ps4GcnCompileDxbcGsStreamOutput(builder.Data, builder.Len, &position, 1u, &stride, 1u,
                                                     0u, &layout, &geometry, &copy_vs));
        CHECK(name, (layout.OutputFlags != 0u) == (layer || viewport));
        init_program_vm(&vm, &copy_vs, 1u);
        Gcn2SemSetSgprs(&vm, 0u, ring_desc, 4u);
        Gcn2SemSetLaneVgpr(&vm, 0u, 0u, 0u);
        vm.Sgprs[6] = vm.Sgprs[7] = 0u; /* Stream 0 and no space in the buffer. */
        CHECK(name, !Gcn2SemMapMemory(&vm, ring_base, ring, sizeof(ring), 0));
        if (Gcn2SemRun(&vm))
        {
            fprintf(stderr, "FAIL [%s] stream output %u: %s\n", name, variant, Gcn2SemError(&vm));
            goto done;
        }
        CHECK(name, vm.ExportMask[Position] == 0xfu && vm.ExportMask[Param] != 0u &&
                    /* The distances take the place after the position. */
                    vm.ExportMask[Misc] == (distance ? 3u : 0u) && vm.ExportMask[Distance] == 0u);
        Ps4GcnFreeProgram(&geometry);
        Ps4GcnFreeProgram(&copy_vs);
    }
    result = 0;
done:
    Ps4GcnFreeProgram(&geometry);
    Ps4GcnFreeProgram(&copy_vs);
    return result;
}

/* Three vertices with 16 inputs each and 16 outputs need more VGPRs than there are. */
/* SV_VertexID and SV_InstanceID that the VS passed on come from the ring, next to another input. */
static int
test_geometry_shader_passed_ids(void)
{
    const char *name = "DXBC geometry shader with SV_VertexID and SV_InstanceID inputs";
    const uint64_t input_base = UINT64_C(0x8000000), output_base = UINT64_C(0x9000000);
    static const uint32_t ids[2] = {PS4_SV_VERTEX_ID, PS4_SV_INSTANCE_ID};
    uint32_t input[512] = {0}, output[16] = {0}, desc[8], start, i;
    SM4_BUF builder;
    PS4_GCN_POINT_GS_LAYOUT layout;
    PS4_GCN_PROGRAM geometry = {0}, copy_vs = {0};
    static GCN2_SEM_VM vm;
    int result = -1;

    sm4_init(&builder, 2u);
    start = sm4_begin(&builder, 0x61u); /* dcl_input_siv v[1][0].xyzw, position */
    sm4_input_vertex(&builder, 0xf2u, 1u, 0u);
    sm4_push(&builder, PS4_SV_POSITION);
    sm4_end(&builder, start);
    for (i = 0u; i < ARRAY_SIZE(ids); ++i)
    {
        start = sm4_begin(&builder, 0x60u); /* dcl_input_sgv v[1][1].x and .y */
        sm4_input_vertex(&builder, 0x02u | (0x10u << i), 1u, 1u);
        sm4_push(&builder, ids[i]);
        sm4_end(&builder, start);
    }
    start = sm4_begin(&builder, 0x5fu); /* dcl_input v[1][1].zw */
    sm4_input_vertex(&builder, 0xc2u, 1u, 1u);
    sm4_end(&builder, start);
    sm4_push(&builder, 0x0100085du);
    sm4_push(&builder, 0x0100085cu);
    sm4_decl_outputs(&builder, 2u);
    sm4_push(&builder, 0x0200005eu);
    sm4_push(&builder, 1u);
    for (i = 0u; i < 2u; ++i)
    {
        start = sm4_begin(&builder, 0x36u);
        sm4_destination(&builder, 2u, i, 15u);
        sm4_input_vertex(&builder, 0xe46u, 0u, i);
        sm4_end(&builder, start);
    }
    sm4_instruction0(&builder, 0x13u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);
    if (Ps4GcnCompileDxbcPointGs(builder.Data, builder.Len, &layout, &geometry, &copy_vs))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, geometry.ErrorMsg);
        return -1;
    }
    if (layout.InputMask[0] != 15u || layout.InputMask[1] != 15u || layout.EsItemDwords != 8u ||
        layout.GsVertexDwords != 8u)
    {
        fprintf(stderr, "FAIL [%s]: ring layout\n", name);
        goto done;
    }
    for (i = 0u; i < 8u; ++i)
        input[i * 64u] = 0x100u + i;
    set_buffer_descriptor(desc, input_base, sizeof(input));
    set_buffer_descriptor(desc + 4u, output_base, sizeof(output));
    init_program_vm(&vm, &geometry, 1u);
    Gcn2SemSetSgprs(&vm, 0u, desc, 8u);
    if (Gcn2SemMapMemory(&vm, input_base, input, sizeof(input), 0) ||
        Gcn2SemMapMemory(&vm, output_base, output, sizeof(output), 1) || Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    for (i = 0u; i < 8u; ++i)
        if (output[i] != 0x100u + i)
        {
            fprintf(stderr, "FAIL [%s]: output %u = 0x%08x\n", name, i, output[i]);
            goto done;
        }
    result = 0;
done:
    Ps4GcnFreeProgram(&geometry);
    Ps4GcnFreeProgram(&copy_vs);
    return result;
}

static int
test_wide_geometry_shader(void)
{
    const char *name = "DXBC geometry shader with more registers than VGPRs";
    enum { Vertices = 3, Registers = 16 };
    const uint64_t input_base = UINT64_C(0x8000000), output_base = UINT64_C(0x9000000);
    static uint32_t input[Registers * 4u * 64u], output[Registers * 4u];
    uint32_t input_desc[4], output_desc[4], start, vertex, reg, component;
    SM4_BUF builder;
    PS4_GCN_POINT_GS_LAYOUT layout;
    PS4_GCN_PROGRAM geometry = {0}, copy_vs = {0};
    static GCN2_SEM_VM vm;
    int result = -1;

    sm4_init(&builder, 2u);
    for (reg = 0u; reg < Registers; ++reg)
    {
        start = sm4_begin(&builder, reg ? 0x5fu : 0x61u);
        sm4_input_vertex(&builder, 0xf2u, Vertices, reg);
        if (!reg)
            sm4_push(&builder, PS4_SV_POSITION);
        sm4_end(&builder, start);
    }
    sm4_push(&builder, 0x0100185du);
    sm4_push(&builder, 0x0100285cu);
    sm4_decl_outputs(&builder, Registers);
    sm4_push(&builder, 0x0200005eu);
    sm4_push(&builder, 1u);
    for (reg = 0u; reg < Registers; ++reg)
    {
        start = sm4_begin(&builder, 0x1eu); /* iadd o#, v[a][#], v[b][15 - #] */
        sm4_destination(&builder, 2u, reg, 15u);
        sm4_input_vertex(&builder, 0xe46u, reg % 3u, reg);
        sm4_input_vertex(&builder, 0xe46u, (reg + 1u) % 3u, Registers - 1u - reg);
        sm4_end(&builder, start);
    }
    sm4_instruction0(&builder, 0x13u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    if (Ps4GcnCompileDxbcPointGs(builder.Data, builder.Len, &layout, &geometry, &copy_vs))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, geometry.ErrorMsg);
        return -1;
    }
    CHECK(name, layout.InputVertices == Vertices && layout.EsItemDwords == Registers * 4u);
    set_buffer_descriptor(input_desc, input_base, sizeof(input));
    set_buffer_descriptor(output_desc, output_base, sizeof(output));
    for (vertex = 0u; vertex < Vertices; ++vertex)
        for (reg = 0u; reg < Registers; ++reg)
            for (component = 0u; component < 4u; ++component)
                input[vertex + (reg * 4u + component) * 64u] = 0x10000u * vertex + 0x100u * reg + component;
    init_program_vm(&vm, &geometry, 1u);
    Gcn2SemSetSgprs(&vm, 0u, input_desc, 4u);
    Gcn2SemSetSgprs(&vm, 4u, output_desc, 4u);
    Gcn2SemSetLaneVgpr(&vm, 1u, 0u, 1u);
    Gcn2SemSetLaneVgpr(&vm, 3u, 0u, 2u);
    CHECK(name, !Gcn2SemMapMemory(&vm, input_base, input, sizeof(input), 0) &&
                !Gcn2SemMapMemory(&vm, output_base, output, sizeof(output), 1));
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, Gcn2SemError(&vm));
        goto done;
    }
    for (reg = 0u; reg < Registers; ++reg)
        for (component = 0u; component < 4u; ++component)
            CHECK(name, output[reg * 4u + component] ==
                        0x10000u * (reg % 3u + (reg + 1u) % 3u) + 0x100u * (Registers - 1u) + 2u * component);
    result = 0;
done:
    Ps4GcnFreeProgram(&geometry);
    Ps4GcnFreeProgram(&copy_vs);
    return result;
}

static int
test_wave64_divergent_loop(void)
{
    const char *name = "DXBC divergent loop across wave64 high lanes";
    SM4_BUF builder;
    PS4_GCN_PROGRAM program = {0};
    GCN2_SEM_VM vm;
    uint32_t start, lane;
    int result = -1;

    sm4_init(&builder, 1u);
    sm4_destination_declaration(&builder, 0x60u, 0u, 1u, 1,
                                PS4_SV_VERTEX_ID);
    sm4_decl_outputs(&builder, 2u);
    sm4_decl_temps(&builder, 2u);
    start = sm4_begin(&builder, 0x36u);
    sm4_destination(&builder, 0u, 0u, 1u);
    sm4_immediate_scalar(&builder, 0u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x30u);
    sm4_binary_imm(&builder, 0x1eu, 0u, 0u, 1u, 0u, 0u, 0u, 1u);
    sm4_binary(&builder, 0x4fu, 0u, 1u, 1u,
               0u, 0u, 0u, 1u, 0u, 0u);
    start = sm4_begin(&builder, 0x03u);
    sm4_source_scalar(&builder, 0u, 1u, 0u);
    sm4_end(&builder, start);
    sm4_instruction0(&builder, 0x16u);
    sm4_mov(&builder, 2u, 1u, 15u, 0u, 0u, 0x00u);
    sm4_instruction0(&builder, 0x3eu);
    sm4_finish(&builder);

    if (compile_and_run(name, &builder, UINT64_MAX, &program, &vm))
        goto done;
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
    {
        uint32_t expected = lane ? lane : 1u;
        if (check_export_u32(name, &vm, &program, 1u, 0u, lane, expected))
            goto done;
    }
    CHECK(name, vm.InstructionCounts[0][0x09u] != 0u);
    CHECK(name, vm.InstructionCounts[1][0x04u] != 0u);
    CHECK(name, vm.InstructionCounts[7][0xc1u] != 0u);
    result = 0;
done:
    Ps4GcnFreeProgram(&program);
    return result;
}

int
main(int argc, char **argv)
{
    int failures = 0;

    if (argc == 2 && !strcmp(argv[1], "--emit-geometry-gs-probe"))
        return emit_geometry_gs_probe();
    if (argc == 2 && !strcmp(argv[1], "--emit-so-slots-probe"))
        return emit_so_slots_probe();
    if (argc == 2 && !strcmp(argv[1], "--emit-gs-so-probe"))
        return emit_gs_so_probe();

    failures += test_integer_alu() != 0;
    failures += test_float_control_flow() != 0;
    failures += test_float_math_and_conversion() != 0;
    failures += test_sincos_large_angles() != 0;
    failures += test_vertex_fetch_and_constant_buffer() != 0;
    failures += test_vertex_fetch_32_elements() != 0;
    failures += test_compute_memory_and_atomics() != 0;
    failures += test_pixel_interpolation() != 0;
    failures += test_quad_derivatives() != 0;
    failures += test_pixel_discard_mask() != 0;
    failures += test_helper_pixel_writes() != 0;
    failures += test_texture_sampling() != 0;
    failures += test_image_store_and_atomic() != 0;
    failures += test_vertex_shader_as_ls() != 0;
    failures += test_vertex_id_as_ls() != 0;
    failures += test_point_geometry_shader() != 0;
    failures += test_dynamic_geometry_shader() != 0;
    failures += test_geometry_shader_resources() != 0;
    failures += test_srv_table_slots() != 0;
#ifndef GCN_FIRST_LAYOUT /* The fixtures hold the code of the fixed register layout. */
    failures += test_geometry_gs_probe_fixture() != 0;
    failures += test_so_slots_probe_fixture() != 0;
    failures += test_gs_so_probe_fixture() != 0;
#endif
    failures += test_instanced_export_shader() != 0;
    failures += test_export_shader_missing_outputs() != 0;
    failures += test_gs_raster_stream() != 0;
    failures += test_geometry_shader_system_outputs() != 0;
    failures += test_geometry_shader_passed_ids() != 0;
    failures += test_wide_geometry_shader() != 0;
    failures += test_wave64_divergent_loop() != 0;
    if (failures)
    {
        fprintf(stderr, "=== %d GCN2 semantic suite failure(s) ===\n",
                failures);
        return 1;
    }
    puts("=== GCN2 semantic suite: compiler outputs matched wave64 reference ===");
    return 0;
}
