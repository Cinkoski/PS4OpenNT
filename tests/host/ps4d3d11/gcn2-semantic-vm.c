/*
 * PROJECT:     PS4 OpenNT host tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Strict GFX7 machine-code semantics for compiler verification
 */

#include "gcn2-semantic-vm.h"

#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef UINT32_C
#define UINT32_C(value) value##u
#endif

typedef enum _GCN2_SEM_CLASS
{
    GCN2_CLASS_SOPP = 0,
    GCN2_CLASS_SOP1,
    GCN2_CLASS_SOP2,
    GCN2_CLASS_SMRD,
    GCN2_CLASS_VINTRP,
    GCN2_CLASS_VOP1,
    GCN2_CLASS_VOP2,
    GCN2_CLASS_VOP3,
    GCN2_CLASS_DS,
    GCN2_CLASS_MUBUF,
    GCN2_CLASS_MIMG,
    GCN2_CLASS_EXP
} GCN2_SEM_CLASS;

#define GCN_SRC_VCC_LO       0x6Au
#define GCN_SRC_M0           0x7Cu
#define GCN_SRC_EXEC_LO      0x7Eu
#define GCN_SRC_ZERO         0x80u
#define GCN_SRC_ONE_INT      0x81u
#define GCN_SRC_NEG1_INT     0xC1u
#define GCN_SRC_HALF         0xF0u
#define GCN_SRC_NEG_HALF     0xF1u
#define GCN_SRC_ONE_F32      0xF2u
#define GCN_SRC_NEG_ONE_F32  0xF3u
#define GCN_SRC_TWO_F32      0xF4u
#define GCN_SRC_NEG_TWO_F32  0xF5u
#define GCN_SRC_FOUR_F32     0xF6u
#define GCN_SRC_NEG_FOUR_F32 0xF7u
#define GCN_SRC_LITERAL      0xFFu

static int
vm_fail(GCN2_SEM_VM *vm, const char *format, ...)
{
    va_list args;

    if (!vm->Error[0])
    {
        va_start(args, format);
        vsnprintf(vm->Error, sizeof(vm->Error), format, args);
        va_end(args);
    }
    return -1;
}

static uint32_t
as_u32(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static float
as_f32(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static uint64_t
lane_bit(uint32_t lane)
{
    return UINT64_C(1) << lane;
}

static int
lane_active(const GCN2_SEM_VM *vm, uint32_t lane)
{
    return (vm->Exec & lane_bit(lane)) != 0;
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
read_scalar32(const GCN2_SEM_VM *vm, uint32_t source, uint32_t literal)
{
    if (source < GCN2_SEM_MAX_SGPRS)
        return vm->Sgprs[source];
    if (source == GCN_SRC_VCC_LO)
        return (uint32_t)vm->Vcc;
    if (source == GCN_SRC_VCC_LO + 1u)
        return (uint32_t)(vm->Vcc >> 32);
    if (source == GCN_SRC_M0)
        return vm->M0;
    if (source == GCN_SRC_EXEC_LO)
        return (uint32_t)vm->Exec;
    if (source == GCN_SRC_EXEC_LO + 1u)
        return (uint32_t)(vm->Exec >> 32);
    if (source >= 0x80u && source <= 0xC0u)
        return source - 0x80u;
    if (source >= 0xC1u && source <= 0xD0u)
        return (uint32_t)(-(int32_t)(source - 0xC0u));
    switch (source)
    {
        case GCN_SRC_HALF:         return 0x3F000000u;
        case GCN_SRC_NEG_HALF:     return 0xBF000000u;
        case GCN_SRC_ONE_F32:      return 0x3F800000u;
        case GCN_SRC_NEG_ONE_F32:  return 0xBF800000u;
        case GCN_SRC_TWO_F32:      return 0x40000000u;
        case GCN_SRC_NEG_TWO_F32:  return 0xC0000000u;
        case GCN_SRC_FOUR_F32:     return 0x40800000u;
        case GCN_SRC_NEG_FOUR_F32: return 0xC0800000u;
        case GCN_SRC_LITERAL:      return literal;
        default:                   return 0u;
    }
}

static uint64_t
read_scalar64(const GCN2_SEM_VM *vm, uint32_t source)
{
    if ((source < GCN2_SEM_MAX_SGPRS) ||
        source == GCN_SRC_VCC_LO || source == GCN_SRC_EXEC_LO)
        return (uint64_t)read_scalar32(vm, source, 0u) |
               ((uint64_t)read_scalar32(vm, source + 1u, 0u) << 32);
    if (source >= 0xC1u && source <= 0xD0u)
        return (uint64_t)(int64_t)(int32_t)read_scalar32(vm, source, 0u);
    if ((source >= 0x80u && source <= 0xC0u) ||
        (source >= 0xF0u && source <= 0xF7u) ||
        source == GCN_SRC_LITERAL)
        return read_scalar32(vm, source, 0u);
    return (uint64_t)read_scalar32(vm, source, 0u) |
           ((uint64_t)read_scalar32(vm, source + 1u, 0u) << 32);
}

static int
scalar_source_valid(uint32_t source, int pair)
{
    if (source < GCN2_SEM_MAX_SGPRS)
        return !pair || source + 1u < GCN2_SEM_MAX_SGPRS;
    if (source == GCN_SRC_VCC_LO || source == GCN_SRC_EXEC_LO)
        return pair || 1;
    return (source >= 0x80u && source <= 0xD0u) ||
           (source >= 0xF0u && source <= 0xF7u) ||
           source == GCN_SRC_LITERAL;
}

static int
write_scalar32(GCN2_SEM_VM *vm, uint32_t destination, uint32_t value)
{
    if (destination < GCN2_SEM_MAX_SGPRS)
        vm->Sgprs[destination] = value;
    else if (destination == GCN_SRC_VCC_LO)
        vm->Vcc = (vm->Vcc & UINT64_C(0xffffffff00000000)) | value;
    else if (destination == GCN_SRC_VCC_LO + 1u)
        vm->Vcc = (vm->Vcc & UINT64_C(0xffffffff)) | ((uint64_t)value << 32);
    else if (destination == GCN_SRC_M0)
        vm->M0 = value;
    else if (destination == GCN_SRC_EXEC_LO)
        vm->Exec = (vm->Exec & UINT64_C(0xffffffff00000000)) | value;
    else if (destination == GCN_SRC_EXEC_LO + 1u)
        vm->Exec = (vm->Exec & UINT64_C(0xffffffff)) | ((uint64_t)value << 32);
    else
        return vm_fail(vm, "invalid scalar destination s%u", destination);
    return 0;
}

static int
write_scalar64(GCN2_SEM_VM *vm, uint32_t destination, uint64_t value)
{
    if (destination == GCN_SRC_VCC_LO)
        vm->Vcc = value;
    else if (destination == GCN_SRC_EXEC_LO)
        vm->Exec = value;
    else if (destination < GCN2_SEM_MAX_SGPRS &&
             destination + 1u < GCN2_SEM_MAX_SGPRS)
    {
        vm->Sgprs[destination] = (uint32_t)value;
        vm->Sgprs[destination + 1u] = (uint32_t)(value >> 32);
    }
    else
        return vm_fail(vm, "invalid scalar-64 destination s%u", destination);
    return 0;
}

static uint32_t
read_vector_source(const GCN2_SEM_VM *vm, uint32_t source, uint32_t literal,
                   uint32_t lane)
{
    return source >= 256u && source < 256u + GCN2_SEM_MAX_VGPRS
        ? vm->Vgprs[source - 256u][lane]
        : read_scalar32(vm, source, literal);
}

static uint32_t
apply_vop3_modifier(uint32_t value, int abs_value, int neg_value)
{
    if (abs_value)
        value &= 0x7fffffffu;
    if (neg_value)
        value ^= 0x80000000u;
    return value;
}

static uint32_t
bfe_u32(uint32_t value, uint32_t offset, uint32_t width)
{
    offset &= 31u;
    width &= 31u;
    if (width == 0u)
        return 0u;
    if (width >= 32u - offset)
    {
        uint32_t mask = UINT32_MAX << offset;
        return (value & mask) >> offset;
    }
    return (value >> offset) & ((UINT32_C(1) << width) - 1u);
}

static uint32_t
bfe_i32(uint32_t value, uint32_t offset, uint32_t width)
{
    uint32_t extracted = bfe_u32(value, offset, width);
    width &= 31u;
    if (width && width < 32u && (extracted & (UINT32_C(1) << (width - 1u))))
        extracted |= UINT32_MAX << width;
    return extracted;
}

static uint16_t
f32_to_f16_bits(float value, int round_toward_zero)
{
    uint32_t x = as_u32(value);
    uint32_t sign = (x >> 16) & 0x8000u;
    int exponent = (int)((x >> 23) & 0xffu) - 127;
    uint32_t mantissa = x & 0x7fffffu;
    uint32_t half;

    if ((x & 0x7fffffffu) == 0u)
        return (uint16_t)sign;
    if ((x & 0x7f800000u) == 0x7f800000u)
        return (uint16_t)(sign | 0x7c00u |
                          (mantissa ? 0x200u : 0u));
    if (exponent > 15)
        return (uint16_t)(sign | 0x7c00u);
    if (exponent < -24)
        return (uint16_t)sign;
    if (exponent < -14)
    {
        int shift = (-14 - exponent) + 13;
        uint32_t rounded = (mantissa | 0x800000u) >> shift;
        if (!round_toward_zero)
        {
            uint32_t remainder = (mantissa | 0x800000u) & ((UINT32_C(1) << shift) - 1u);
            uint32_t halfway = UINT32_C(1) << (shift - 1u);
            if (remainder > halfway || (remainder == halfway && (rounded & 1u)))
                ++rounded;
        }
        return (uint16_t)(sign | (rounded & 0x3ffu));
    }
    half = sign | (uint32_t)(exponent + 15) << 10;
    if (round_toward_zero)
        half |= mantissa >> 13;
    else
    {
        uint32_t rounded = mantissa >> 13;
        uint32_t remainder = mantissa & 0x1fffu;
        if (remainder > 0x1000u || (remainder == 0x1000u && (rounded & 1u)))
        {
            ++rounded;
            if (rounded == 0x400u)
            {
                rounded = 0u;
                half += 0x0400u;
            }
        }
        half |= rounded;
    }
    return (uint16_t)half;
}

static float
f16_to_f32_bits(uint16_t value)
{
    uint32_t sign = (uint32_t)(value & 0x8000u) << 16;
    uint32_t exponent = (value >> 10) & 0x1fu;
    uint32_t mantissa = value & 0x3ffu;
    uint32_t bits;

    if (exponent == 0u)
    {
        if (mantissa == 0u)
            bits = sign;
        else
        {
            int shift = 0;
            uint32_t normalized = mantissa;
            while (!(normalized & 0x400u))
            {
                normalized <<= 1;
                ++shift;
            }
            normalized &= 0x3ffu;
            bits = sign | (uint32_t)(112 - shift) << 23 |
                   (normalized << 13);
        }
    }
    else if (exponent == 31u)
        bits = sign | 0x7f800000u | (mantissa << 13);
    else
        bits = sign | (exponent + 112u) << 23 | (mantissa << 13);
    return as_f32(bits);
}

static int32_t
u32_to_i32(uint32_t value)
{
    int32_t converted;
    memcpy(&converted, &value, sizeof(converted));
    return converted;
}

static uint32_t
clamp_f32_bits(uint32_t value, int clamp)
{
    float f = as_f32(value);
    if (!clamp)
        return value;
    if (isnan(f))
        return 0u;
    if (f <= 0.0f)
        return 0u;
    if (f >= 1.0f)
        return 0x3f800000u;
    return value;
}

static int
mem_access(GCN2_SEM_VM *vm, uint64_t address, size_t size, int write,
           uint8_t **data)
{
    uint32_t i;

    if (vm->ScratchBytes)
    {
        const uint64_t table = ((uint64_t)vm->ScratchTable[1] << 32 | vm->ScratchTable[0]) + vm->ScratchTableOffset;
        const uint64_t wave = GCN2_SEM_SCRATCH_BASE + vm->ScratchWaveOffset;

        if (!write && address >= table && address + size <= table + sizeof(vm->ScratchDesc))
        {
            *data = (uint8_t *)vm->ScratchDesc + (size_t)(address - table);
            return 0;
        }
        if (address >= wave && address + size <= wave + vm->ScratchBytes)
        {
            *data = vm->Scratch + (size_t)(address - wave);
            return 0;
        }
    }
    for (i = 0; i < vm->RegionCount; ++i)
    {
        GCN2_SEM_REGION *region = &vm->Regions[i];
        uint64_t end = region->Base + (uint64_t)region->Size;
        uint64_t requested = address + (uint64_t)size;

        if (address < region->Base || requested < address || requested > end)
            continue;
        if (write && !region->Writable)
            return vm_fail(vm, "write to read-only memory at 0x%llx",
                           (unsigned long long)address);
        *data = region->Data + (size_t)(address - region->Base);
        return 0;
    }
    return vm_fail(vm, "unmapped %zu-byte %s at 0x%llx", size,
                   write ? "store" : "load",
                   (unsigned long long)address);
}

static int
mem_load_u32(GCN2_SEM_VM *vm, uint64_t address, uint32_t *value)
{
    uint8_t *data;
    if (mem_access(vm, address, sizeof(*value), 0, &data))
        return -1;
    memcpy(value, data, sizeof(*value));
    return 0;
}

static int
mem_store_u32(GCN2_SEM_VM *vm, uint64_t address, uint32_t value)
{
    uint8_t *data;
    if (mem_access(vm, address, sizeof(value), 1, &data))
        return -1;
    memcpy(data, &value, sizeof(value));
    return 0;
}

void
Gcn2SemInit(GCN2_SEM_VM *vm, const uint32_t *code, uint32_t code_dwords,
            uint64_t exec_mask)
{
    memset(vm, 0, sizeof(*vm));
    vm->Code = code;
    vm->CodeDwords = code_dwords;
    vm->Exec = exec_mask;
}

int
Gcn2SemMapMemory(GCN2_SEM_VM *vm, uint64_t base, void *data, size_t size,
                 int writable)
{
    GCN2_SEM_REGION *region;
    uint32_t i;
    if (!data || size == 0u || vm->RegionCount >= GCN2_SEM_MAX_REGIONS)
        return vm_fail(vm, "invalid memory mapping");
    for (i = 0; i < vm->RegionCount; ++i)
    {
        uint64_t other_end = vm->Regions[i].Base + vm->Regions[i].Size;
        if (!(base >= other_end ||
              vm->Regions[i].Base >= base + (uint64_t)size))
            return vm_fail(vm, "overlapping semantic memory mapping");
    }
    region = &vm->Regions[vm->RegionCount++];
    region->Base = base;
    region->Data = (uint8_t *)data;
    region->Size = size;
    region->Writable = writable;
    return 0;
}

void
Gcn2SemSetScratch(GCN2_SEM_VM *vm, uint8_t *data, uint32_t bytes, uint32_t wave_offset,
                  uint32_t wave_sgpr, uint32_t table_sgpr, uint32_t table_offset)
{
    vm->Scratch = data;
    vm->ScratchBytes = bytes;
    vm->ScratchWaveOffset = wave_offset;
    vm->ScratchWaveSgpr = wave_sgpr;
    vm->ScratchTableSgpr = table_sgpr;
    vm->ScratchTableOffset = table_offset;
    /* Swizzle enable, no range check, R32_FLOAT, 4-byte elements, 64 lanes, ADD_TID_ENABLE. */
    vm->ScratchDesc[0] = (uint32_t)GCN2_SEM_SCRATCH_BASE;
    vm->ScratchDesc[1] = (uint32_t)(GCN2_SEM_SCRATCH_BASE >> 32) | (1u << 31);
    vm->ScratchDesc[2] = UINT32_MAX;
    vm->ScratchDesc[3] = 0x4u | (0x5u << 3) | (0x6u << 6) | (0x7u << 9) | (7u << 12) | (4u << 15) |
                         (1u << 19) | (3u << 21) | (1u << 23);
}

void
Gcn2SemSetLaneVgpr(GCN2_SEM_VM *vm, uint32_t vgpr, uint32_t lane,
                   uint32_t value)
{
    if (vgpr < GCN2_SEM_MAX_VGPRS && lane < GCN2_SEM_MAX_LANES)
        vm->Vgprs[vgpr][lane] = value;
}

void
Gcn2SemSetInterpPlane(GCN2_SEM_VM *vm, uint32_t attribute,
                      uint32_t component, uint32_t vertex,
                      uint32_t lane, uint32_t value)
{
    if (attribute < GCN2_SEM_MAX_EXPORTS && component < 4u &&
        vertex < 3u && lane < GCN2_SEM_MAX_LANES)
        vm->InterpPlane[attribute][component][vertex][lane] = value;
}

void
Gcn2SemSetSgprs(GCN2_SEM_VM *vm, uint32_t base, const uint32_t *values,
                uint32_t count)
{
    uint32_t i;
    for (i = 0; i < count && base + i < GCN2_SEM_MAX_SGPRS; ++i)
        vm->Sgprs[base + i] = values[i];
}

const char *
Gcn2SemError(const GCN2_SEM_VM *vm)
{
    return vm->Error;
}

static int
execute_sopp(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t *next_pc)
{
    uint32_t op = (dw0 >> 16) & 0x7fu;
    int16_t immediate = (int16_t)(dw0 & 0xffffu);
    int branch = 0;

    ++vm->InstructionCounts[GCN2_CLASS_SOPP][op];
    switch (op)
    {
        case 0x0Au:
            vm->AtBarrier = vm->StopAtBarrier;
            break;
        case 0x00u:
        case 0x0Cu:
            break;
        case 0x10u:
            /* Done, or cut and emit of the stream in bits 9:8. */
            if (immediate != 0x03u && ((immediate & ~0x330) != 0x02 || !(immediate & 0x30)))
                return vm_fail(vm, "unsupported SOPP SENDMSG 0x%x", immediate);
            if (!vm->Exec)
                return vm_fail(vm, "SENDMSG with an empty EXEC mask at PC %u", vm->Pc);
            if (vm->MessageCount == GCN2_SEM_MAX_MESSAGES)
                return vm_fail(vm, "too many SENDMSG instructions");
            vm->MessageExec[vm->MessageCount] = vm->Exec;
            vm->Messages[vm->MessageCount++] = (uint32_t)immediate;
            break;
        case 0x01u:
            vm->Ended = 1;
            return 0;
        case 0x02u:
            branch = 1;
            break;
        case 0x04u:
            branch = !vm->Scc;
            break;
        case 0x05u:
            branch = vm->Scc != 0;
            break;
        case 0x06u:
            branch = vm->Vcc == 0u;
            break;
        case 0x07u:
            branch = vm->Vcc != 0u;
            break;
        case 0x08u:
            branch = vm->Exec == 0u;
            break;
        case 0x09u:
            branch = vm->Exec != 0u;
            break;
        default:
            return vm_fail(vm, "unsupported SOPP opcode 0x%x at PC %u",
                           op, vm->Pc);
    }
    if (branch)
        *next_pc = (uint32_t)((int32_t)*next_pc + immediate);
    return 0;
}

static int
execute_sop1(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t *next_pc)
{
    uint32_t op = (dw0 >> 8) & 0xffu;
    uint32_t destination = (dw0 >> 16) & 0x7fu;
    uint32_t source = dw0 & 0xffu;
    uint32_t literal = 0;
    int is64 = op == 0x04u || op == 0x08u || op == 0x0Au || op == 0x20u ||
               op == 0x24u || op == 0x25u;
    uint64_t value64, result64;

    ++vm->InstructionCounts[GCN2_CLASS_SOP1][op];
    if (source == GCN_SRC_LITERAL)
    {
        if (*next_pc >= vm->CodeDwords)
            return vm_fail(vm, "truncated SOP1 literal at PC %u", vm->Pc);
        literal = vm->Code[(*next_pc)++];
    }
    if (!scalar_source_valid(source, is64))
        return vm_fail(vm, "invalid SOP1 source 0x%x at PC %u",
                       source, vm->Pc);
    if (is64)
        value64 = read_scalar64(vm, source);
    else
        value64 = read_scalar32(vm, source, literal);

    switch (op)
    {
        case 0x03u:
            return write_scalar32(vm, destination, (uint32_t)value64);
        case 0x04u:
            return write_scalar64(vm, destination, value64);
        case 0x08u:
            result64 = ~value64;
            vm->Scc = result64 != 0u;
            return write_scalar64(vm, destination, result64);
        case 0x0Au:
            if (destination != GCN_SRC_EXEC_LO)
                return vm_fail(vm, "s_wqm_b64 destination is not EXEC");
            result64 = 0u;
            for (uint32_t lane = 0; lane < GCN2_SEM_MAX_LANES; lane += 4u)
                if (value64 & (UINT64_C(15) << lane))
                    result64 |= UINT64_C(15) << lane;
            vm->Exec = result64;
            return 0;
        case 0x1Du: /* s_bitset1_b32 */
            return write_scalar32(vm, destination,
                                  read_scalar32(vm, destination, 0u) | 1u << (value64 & 31u));
        case 0x1Fu: /* s_getpc_b64: the address of the next instruction */
            return write_scalar64(vm, destination, GCN2_SEM_CODE_BASE + (uint64_t)*next_pc * 4u);
        case 0x20u: /* s_setpc_b64 */
            if (value64 < GCN2_SEM_CODE_BASE || (value64 & 3u) ||
                (value64 - GCN2_SEM_CODE_BASE) / 4u >= vm->CodeDwords)
                return vm_fail(vm, "s_setpc_b64 leaves the shader at PC %u", vm->Pc);
            *next_pc = (uint32_t)((value64 - GCN2_SEM_CODE_BASE) / 4u);
            return 0;
        case 0x24u:
        {
            uint64_t saved = vm->Exec;
            if (write_scalar64(vm, destination, saved))
                return -1;
            vm->Exec &= value64;
            vm->Scc = vm->Exec != 0u;
            return 0;
        }
        case 0x25u:
        {
            uint64_t saved = vm->Exec;
            if (write_scalar64(vm, destination, saved))
                return -1;
            vm->Exec |= value64;
            vm->Scc = vm->Exec != 0u;
            return 0;
        }
        default:
            return vm_fail(vm, "unsupported SOP1 opcode 0x%x at PC %u",
                           op, vm->Pc);
    }
}

static int
execute_sop2(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t *next_pc)
{
    uint32_t op = (dw0 >> 23) & 0x7fu;
    uint32_t destination = (dw0 >> 16) & 0x7fu;
    uint32_t source1 = (dw0 >> 8) & 0xffu;
    uint32_t source0 = dw0 & 0xffu;
    uint32_t literal = 0;
    int is64 = op == 0x0fu || op == 0x11u || op == 0x13u ||
               op == 0x15u;
    uint64_t lhs, rhs, result = 0;
    uint32_t lhs32, rhs32;

    ++vm->InstructionCounts[GCN2_CLASS_SOP2][op];
    if (source0 == GCN_SRC_LITERAL || source1 == GCN_SRC_LITERAL)
    {
        if (*next_pc >= vm->CodeDwords)
            return vm_fail(vm, "truncated SOP2 literal at PC %u", vm->Pc);
        literal = vm->Code[(*next_pc)++];
    }
    if (!scalar_source_valid(source0, is64) ||
        !scalar_source_valid(source1, is64))
        return vm_fail(vm, "invalid SOP2 source at PC %u", vm->Pc);
    lhs = is64 ? read_scalar64(vm, source0)
               : read_scalar32(vm, source0, literal);
    rhs = is64 ? read_scalar64(vm, source1)
               : read_scalar32(vm, source1, literal);
    lhs32 = (uint32_t)lhs;
    rhs32 = (uint32_t)rhs;

    switch (op)
    {
        case 0x00u:
            result = lhs32 + rhs32;
            vm->Scc = (uint64_t)lhs32 + rhs32 > UINT32_MAX;
            break;
        case 0x01u:
            result = lhs32 - rhs32;
            vm->Scc = lhs32 < rhs32;
            break;
        case 0x02u:
        {
            int64_t sum = (int64_t)u32_to_i32(lhs32) +
                          (int64_t)u32_to_i32(rhs32);
            result = (uint32_t)sum;
            vm->Scc = sum < INT32_MIN || sum > INT32_MAX;
            break;
        }
        case 0x03u:
        {
            int64_t difference = (int64_t)u32_to_i32(lhs32) -
                                 (int64_t)u32_to_i32(rhs32);
            result = (uint32_t)difference;
            vm->Scc = difference < INT32_MIN || difference > INT32_MAX;
            break;
        }
        case 0x04u:
        {
            uint64_t sum = (uint64_t)lhs32 + rhs32 + (vm->Scc != 0);
            result = (uint32_t)sum;
            vm->Scc = sum > UINT32_MAX;
            break;
        }
        case 0x07u: result = lhs32 < rhs32 ? lhs32 : rhs32; break;
        case 0x09u: result = lhs32 > rhs32 ? lhs32 : rhs32; break;
        case 0x0Au: result = vm->Scc ? lhs32 : rhs32; break;
        case 0x0Eu: result = lhs32 & rhs32; break;
        case 0x0Fu: result = lhs & rhs; break;
        case 0x10u: result = lhs32 | rhs32; break;
        case 0x11u: result = lhs | rhs; break;
        case 0x12u: result = lhs32 ^ rhs32; break;
        case 0x13u: result = lhs ^ rhs; break;
        case 0x15u: result = lhs & ~rhs; break;
        case 0x1Eu: result = lhs32 << (rhs32 & 31u); break;
        case 0x20u: result = lhs32 >> (rhs32 & 31u); break;
        case 0x26u: result = (uint32_t)(u32_to_i32(lhs32) * u32_to_i32(rhs32)); break;
        case 0x27u:
        {
            uint32_t width = (rhs32 >> 16) & 0x7fu;
            uint32_t offset = rhs32 & 0x1fu;
            result = bfe_u32(lhs32, offset, width);
            break;
        }
        default:
            return vm_fail(vm, "unsupported SOP2 opcode 0x%x at PC %u",
                           op, vm->Pc);
    }
    if (op > 0x04u && op != 0x0Au)
        vm->Scc = result != 0u;
    return is64 ? write_scalar64(vm, destination, result)
                : write_scalar32(vm, destination, (uint32_t)result);
}

static uint32_t
vop1_result(GCN2_SEM_VM *vm, uint32_t op, uint32_t value, uint32_t vdst,
            uint64_t *scalar_result, int *is_scalar)
{
    float f = as_f32(value);
    *is_scalar = 0;
    switch (op)
    {
        case 0x01u: return value;
        case 0x02u:
        {
            uint32_t lane;
            *is_scalar = 1;
            for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
                if (lane_active(vm, lane))
                {
                    *scalar_result = vm->Vgprs[vdst][lane];
                    return (uint32_t)*scalar_result;
                }
            return 0u;
        }
        case 0x05u: return as_u32((float)u32_to_i32(value));
        case 0x06u: return as_u32((float)value);
        case 0x07u: return (uint32_t)(f < 0.0f ? 0u : f);
        case 0x08u: return (uint32_t)(int32_t)f;
        case 0x0Au: return f32_to_f16_bits(f, 0);
        case 0x0Bu: return as_u32(f16_to_f32_bits((uint16_t)value));
        case 0x20u: return as_u32(f - floorf(f));
        case 0x21u: return as_u32(truncf(f));
        case 0x22u: return as_u32(ceilf(f));
        case 0x23u: return as_u32(nearbyintf(f));
        case 0x24u: return as_u32(floorf(f));
        case 0x25u: return as_u32(exp2f(f));
        case 0x27u: return as_u32(log2f(f));
        case 0x2Au: return as_u32(1.0f / f);
        case 0x2Eu: return as_u32(1.0f / sqrtf(f));
        case 0x33u: return as_u32(sqrtf(f));
        /* The hardware takes at most 256 turns in either direction. */
        case 0x35u: return as_u32(fabsf(f) > 256.0f ? 0.0f : sinf(f * (2.0f * 3.14159265358979323846f)));
        case 0x36u: return as_u32(fabsf(f) > 256.0f ? 1.0f : cosf(f * (2.0f * 3.14159265358979323846f)));
        case 0x37u: return ~value;
        case 0x38u:
        {
            uint32_t result = 0;
            uint32_t bit;
            for (bit = 0; bit < 32; ++bit)
                result |= ((value >> (31u - bit)) & 1u) << bit;
            return result;
        }
        case 0x39u:
            return value ? 31u - (uint32_t)__builtin_clz(value) : UINT32_MAX;
        case 0x3Au:
            return value ? (uint32_t)__builtin_ctz(value) : UINT32_MAX;
        case 0x3Bu:
        {
            int32_t signed_value = u32_to_i32(value);
            uint32_t probe = signed_value < 0 ? ~value : value;
            return probe ? 31u - (uint32_t)__builtin_clz(probe) : UINT32_MAX;
        }
        case 0x3Fu:
        {
            int exponent;
            float fraction = frexpf(f, &exponent);
            if (isnan(f))
                exponent = 0;
            (void)fraction;
            return (uint32_t)exponent;
        }
        case 0x40u:
        {
            int exponent;
            return as_u32(frexpf(f, &exponent));
        }
        default:
            vm_fail(vm, "unsupported VOP1 opcode 0x%x at PC %u", op, vm->Pc);
            return 0u;
    }
}

static int
execute_vop1(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t *next_pc)
{
    uint32_t op = (dw0 >> 9) & 0xffu;
    uint32_t destination = (dw0 >> 17) & 0xffu;
    uint32_t source = dw0 & 0x1ffu;
    uint32_t literal = 0;
    uint32_t lane;

    ++vm->InstructionCounts[GCN2_CLASS_VOP1][op];
    if (source == GCN_SRC_LITERAL)
    {
        if (*next_pc >= vm->CodeDwords)
            return vm_fail(vm, "truncated VOP1 literal at PC %u", vm->Pc);
        literal = vm->Code[(*next_pc)++];
    }
    if (op == 0x02u)
    {
        for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
            if (lane_active(vm, lane))
                return write_scalar32(
                    vm, destination,
                    read_vector_source(vm, source, literal, lane));
        return write_scalar32(vm, destination, 0u);
    }
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
    {
        uint64_t unused = 0;
        int is_scalar = 0;
        if (!lane_active(vm, lane))
            continue;
        vm->Vgprs[destination][lane] =
            vop1_result(vm, op,
                        read_vector_source(vm, source, literal, lane),
                        destination, &unused, &is_scalar);
        if (vm->Error[0])
            return -1;
    }
    return 0;
}

static int
execute_vop2(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t *next_pc)
{
    uint32_t op = (dw0 >> 25) & 0x3fu;
    uint32_t destination = (dw0 >> 17) & 0xffu;
    uint32_t vector_source = (dw0 >> 9) & 0xffu;
    uint32_t source0 = dw0 & 0x1ffu;
    uint32_t literal = 0;
    uint32_t lane;
    uint64_t old_vcc = vm->Vcc;

    ++vm->InstructionCounts[GCN2_CLASS_VOP2][op];
    if (source0 == GCN_SRC_LITERAL)
    {
        if (*next_pc >= vm->CodeDwords)
            return vm_fail(vm, "truncated VOP2 literal at PC %u", vm->Pc);
        literal = vm->Code[(*next_pc)++];
    }
    if (op == 0x01u || op == 0x02u)
    {
        /* v_readlane_b32 and v_writelane_b32 ignore EXEC. */
        if (vector_source < GCN2_SEM_MAX_SGPRS)
            lane = vm->Sgprs[vector_source] & 63u;
        else if (vector_source >= 0x80u && vector_source < 0xC0u)
            lane = vector_source - 0x80u;
        else
            return vm_fail(vm, "invalid lane select 0x%x at PC %u", vector_source, vm->Pc);
        if (op == 0x01u)
        {
            if (source0 < 256u || destination >= 0x80u)
                return vm_fail(vm, "invalid v_readlane_b32 at PC %u", vm->Pc);
            return write_scalar32(vm, destination, vm->Vgprs[source0 - 256u][lane]);
        }
        if (source0 >= 256u || source0 == GCN_SRC_LITERAL)
            return vm_fail(vm, "invalid v_writelane_b32 at PC %u", vm->Pc);
        vm->Vgprs[destination][lane] = read_scalar32(vm, source0, 0u);
        return 0;
    }
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
    {
        uint32_t src0, src1, result = 0;
        float f0, f1, rf;
        uint32_t bit = (uint32_t)lane_bit(lane);
        if (!lane_active(vm, lane))
            continue;
        src0 = read_vector_source(vm, source0, literal, lane);
        src1 = vm->Vgprs[vector_source][lane];
        f0 = as_f32(src0);
        f1 = as_f32(src1);
        switch (op)
        {
            case 0x00u:
                result = (vm->Vcc & lane_bit(lane)) ? src1 : src0;
                break;
            case 0x03u: result = as_u32(f0 + f1); break;
            case 0x04u: result = as_u32(f0 - f1); break;
            case 0x05u: result = as_u32(f1 - f0); break;
            case 0x07u:
                rf = f0 * f1;
                result = as_u32(rf == 0.0f ? 0.0f : rf);
                break;
            case 0x08u: result = as_u32(f0 * f1); break;
            case 0x09u:
            {
                int32_t a = (int32_t)(src0 << 8) >> 8;
                int32_t b = (int32_t)(src1 << 8) >> 8;
                result = (uint32_t)(a * b);
                break;
            }
            case 0x0Fu: result = isunordered(f0, f1) ? 0u : as_u32(fminf(f0, f1)); break;
            case 0x10u: result = isunordered(f0, f1) ? 0u : as_u32(fmaxf(f0, f1)); break;
            case 0x11u: result = (uint32_t)(u32_to_i32(src0) < u32_to_i32(src1) ? src0 : src1); break;
            case 0x12u: result = (uint32_t)(u32_to_i32(src0) > u32_to_i32(src1) ? src0 : src1); break;
            case 0x13u: result = src0 < src1 ? src0 : src1; break;
            case 0x14u: result = src0 > src1 ? src0 : src1; break;
            case 0x16u: result = src1 >> (src0 & 31u); break;
            case 0x18u: result = (uint32_t)(u32_to_i32(src1) >> (src0 & 31u)); break;
            case 0x1Au: result = src1 << (src0 & 31u); break;
            case 0x1Bu: result = src0 & src1; break;
            case 0x1Cu: result = src0 | src1; break;
            case 0x1Du: result = src0 ^ src1; break;
            case 0x1Fu: result = as_u32(as_f32(vm->Vgprs[destination][lane]) + f0 * f1); break;
            case 0x2Bu: result = as_u32(ldexpf(f0, u32_to_i32(src1))); break;
            case 0x25u:
            {
                uint64_t sum = (uint64_t)src0 + src1;
                result = (uint32_t)sum;
                if (sum > UINT32_MAX)
                    vm->Vcc |= lane_bit(lane);
                else
                    vm->Vcc &= ~lane_bit(lane);
                break;
            }
            case 0x26u:
                result = src0 - src1;
                if (src0 < src1)
                    vm->Vcc |= lane_bit(lane);
                else
                    vm->Vcc &= ~lane_bit(lane);
                break;
            case 0x27u:
                result = src1 - src0;
                if (src1 < src0)
                    vm->Vcc |= lane_bit(lane);
                else
                    vm->Vcc &= ~lane_bit(lane);
                break;
            default:
                return vm_fail(vm, "unsupported VOP2 opcode 0x%x at PC %u",
                               op, vm->Pc);
        }
        vm->Vgprs[destination][lane] = result;
        (void)bit;
    }
    if (!(op >= 0x25u && op <= 0x27u))
        vm->Vcc = old_vcc;
    return 0;
}

static uint32_t
msad_u8(uint32_t reference, uint32_t value, uint32_t accumulator)
{
    uint32_t i, sum = accumulator;
    for (i = 0; i < 4; ++i)
    {
        int32_t a = (int32_t)((reference >> (8u * i)) & 0xffu);
        int32_t b = (int32_t)((value >> (8u * i)) & 0xffu);
        uint32_t difference = (uint32_t)(a > b ? a - b : b - a);
        if (UINT32_MAX - sum < difference)
            return UINT32_MAX;
        sum += difference;
    }
    return sum;
}

static void
cube_map(float x, float y, float z, uint32_t op, float *result)
{
    float ax = fabsf(x), ay = fabsf(y), az = fabsf(z);
    float major = fmaxf(fmaxf(ax, ay), az);
    uint32_t face;
    float sc, tc, ma;

    if (major == ax)
    {
        face = x >= 0.0f ? 0u : 1u;
        sc = x >= 0.0f ? -z : z;
        tc = -y;
        ma = ax;
    }
    else if (major == ay)
    {
        face = y >= 0.0f ? 2u : 3u;
        sc = x;
        tc = y >= 0.0f ? z : -z;
        ma = ay;
    }
    else
    {
        face = z >= 0.0f ? 4u : 5u;
        sc = x;
        tc = -y;
        ma = az;
    }
    if (op == 0x144u)
        *result = (float)face;
    else if (op == 0x145u)
        *result = sc;
    else if (op == 0x146u)
        *result = tc;
    else
        *result = ma;
}

static int
execute_vop3(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t dw1)
{
    uint32_t op = (dw0 >> 17) & 0x1ffu;
    uint32_t destination = dw0 & 0xffu;
    uint32_t clamp = (dw0 >> 11) & 1u;
    uint32_t abs3 = (dw0 >> 8) & 7u;
    uint32_t neg3 = (dw1 >> 29) & 7u;
    uint32_t source2 = (dw1 >> 18) & 0x1ffu;
    uint32_t source1 = (dw1 >> 9) & 0x1ffu;
    uint32_t source0 = dw1 & 0x1ffu;
    int compare = op < 0x100u;
    uint32_t lane;

    ++vm->InstructionCounts[GCN2_CLASS_VOP3][op & 0xffu];
    if (compare)
    {
        if (!scalar_source_valid(destination, 1))
            return vm_fail(vm, "invalid VOPC destination 0x%x at PC %u",
                           destination, vm->Pc);
        if (write_scalar64(vm, destination, 0u))
            return -1;
    }

    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
    {
        uint32_t src0, src1, src2 = 0, result = 0;
        float f0, f1, f2;
        int condition = 0;
        if (!lane_active(vm, lane))
            continue;
        src0 = apply_vop3_modifier(read_vector_source(vm, source0, 0u, lane),
                                   (abs3 & 1u) != 0, (neg3 & 1u) != 0);
        src1 = apply_vop3_modifier(read_vector_source(vm, source1, 0u, lane),
                                   (abs3 & 2u) != 0, (neg3 & 2u) != 0);
        if (op == 0x100u)
            src2 = read_vector_source(vm, source2, 0u, lane);
        else
            src2 = apply_vop3_modifier(read_vector_source(vm, source2, 0u, lane),
                                       (abs3 & 4u) != 0, (neg3 & 4u) != 0);
        f0 = as_f32(src0);
        f1 = as_f32(src1);
        f2 = as_f32(src2);
        switch (op)
        {
            case 0x001u: condition = f0 < f1; break;
            case 0x002u: condition = f0 == f1; break;
            case 0x003u: condition = f0 <= f1; break;
            case 0x004u: condition = f0 > f1; break;
            case 0x005u: condition = (f0 < f1) || (f0 > f1); break;
            case 0x006u: condition = f0 >= f1; break;
            case 0x007u: condition = !isnan(f0) && !isnan(f1); break;
            case 0x008u: condition = isnan(f0) || isnan(f1); break;
            case 0x00Du: condition = !(f0 == f1); break;
            case 0x081u: condition = u32_to_i32(src0) < u32_to_i32(src1); break;
            case 0x082u: condition = u32_to_i32(src0) == u32_to_i32(src1); break;
            case 0x083u: condition = u32_to_i32(src0) <= u32_to_i32(src1); break;
            case 0x084u: condition = u32_to_i32(src0) > u32_to_i32(src1); break;
            case 0x085u: condition = u32_to_i32(src0) != u32_to_i32(src1); break;
            case 0x086u: condition = u32_to_i32(src0) >= u32_to_i32(src1); break;
            case 0x0C1u: condition = src0 < src1; break;
            case 0x0C2u: condition = src0 == src1; break;
            case 0x0C3u: condition = src0 <= src1; break;
            case 0x0C4u: condition = src0 > src1; break;
            case 0x0C5u: condition = src0 != src1; break;
            case 0x0C6u: condition = src0 >= src1; break;
            case 0x100u:
                condition = source2 == GCN_SRC_VCC_LO
                    ? (vm->Vcc & lane_bit(lane)) != 0u
                    : read_scalar32(vm, source2, 0u) != 0u;
                result = condition ? src1 : src0;
                break;
            case 0x103u: result = as_u32(f0 + f1); break;
            case 0x104u: result = as_u32(f0 - f1); break;
            case 0x108u: result = as_u32(f0 * f1); break;
            case 0x10Fu: result = isunordered(f0, f1) ? 0u : as_u32(fminf(f0, f1)); break;
            case 0x110u: result = isunordered(f0, f1) ? 0u : as_u32(fmaxf(f0, f1)); break;
            case 0x122u: result = popcount_u32(src0) + src1; break;
            case 0x123u:
            {
                uint32_t before = lane < 32u
                    ? (UINT32_C(1) << lane) - 1u
                    : UINT32_MAX;
                result = src1 + popcount_u32(
                    (uint32_t)vm->Exec & src0 & before);
                break;
            }
            case 0x124u:
            {
                uint32_t before = lane >= 32u
                    ? (UINT32_C(1) << (lane - 32u)) - 1u
                    : 0u;
                result = src1 + popcount_u32(
                    (uint32_t)(vm->Exec >> 32) & src0 & before);
                break;
            }
            case 0x12Fu:
                result = f32_to_f16_bits(f0, 1) |
                         ((uint32_t)f32_to_f16_bits(f1, 1) << 16);
                break;
            case 0x130u:
                result = (src0 & 0xffffu) | ((src1 & 0xffffu) << 16);
                break;
            case 0x131u:
                result = (uint32_t)(uint16_t)(int16_t)u32_to_i32(src0) |
                         ((uint32_t)(uint16_t)(int16_t)u32_to_i32(src1) << 16);
                break;
            case 0x141u: result = as_u32(fmaf(f0, f1, f2)); break;
            case 0x144u:
            case 0x145u:
            case 0x146u:
            case 0x147u:
            {
                float cube;
                cube_map(f0, f1, f2, op, &cube);
                result = as_u32(cube);
                break;
            }
            case 0x148u: result = bfe_u32(src0, src1, src2); break;
            case 0x149u: result = bfe_i32(src0, src1, src2); break;
            case 0x14Au:
                result = (src0 & src1) | (src2 & ~src0);
                break;
            case 0x14Bu: result = as_u32(fmaf(f0, f1, f2)); break;
            case 0x157u:
                result = as_u32(fminf(fmaxf(f0, f1), fmaxf(f2, fminf(f0, f1))));
                break;
            case 0x158u:
                result = (uint32_t)(
                    u32_to_i32(src0) > u32_to_i32(src1)
                        ? (u32_to_i32(src1) > u32_to_i32(src2)
                            ? src1
                            : (u32_to_i32(src0) > u32_to_i32(src2)
                                ? src2 : src0))
                        : (u32_to_i32(src0) > u32_to_i32(src2)
                            ? src0
                            : (u32_to_i32(src1) > u32_to_i32(src2)
                                ? src2 : src1)));
                break;
            case 0x159u:
                result = src0 > src1
                    ? (src1 > src2 ? src1 : (src0 > src2 ? src2 : src0))
                    : (src0 > src2 ? src0 : (src1 > src2 ? src2 : src1));
                break;
            case 0x169u:
            {
                uint64_t product = (uint64_t)src0 * src1;
                result = (uint32_t)product;
                break;
            }
            case 0x16Au:
                result = (uint32_t)(((uint64_t)src0 * src1) >> 32);
                break;
            case 0x16Bu:
            {
                int64_t product = (int64_t)u32_to_i32(src0) * u32_to_i32(src1);
                result = (uint32_t)(uint64_t)product;
                break;
            }
            case 0x16Cu:
            {
                int64_t product = (int64_t)u32_to_i32(src0) * u32_to_i32(src1);
                result = (uint32_t)((uint64_t)product >> 32);
                break;
            }
            case 0x171u: result = msad_u8(src0, src1, src2); break;
            case 0x1AAu: result = as_u32(1.0f / f0); break;
            default:
                return vm_fail(vm, "unsupported VOP3 opcode 0x%x at PC %u",
                               op, vm->Pc);
        }
        if (compare)
        {
            uint64_t mask = read_scalar64(vm, destination);
            if (condition)
                mask |= lane_bit(lane);
            if (write_scalar64(vm, destination, mask))
                return -1;
        }
        else
            vm->Vgprs[destination][lane] = clamp_f32_bits(result, clamp);
    }
    return 0;
}

static int
execute_smrd(GCN2_SEM_VM *vm, uint32_t dw0)
{
    uint32_t op = (dw0 >> 22) & 0x1fu;
    uint32_t destination = (dw0 >> 15) & 0x7fu;
    uint32_t base = ((dw0 >> 9) & 0x3fu) << 1;
    uint32_t immediate = (dw0 >> 8) & 1u;
    uint32_t offset_source = dw0 & 0xffu;
    uint32_t count, address_offset, i;
    uint64_t address;

    ++vm->InstructionCounts[GCN2_CLASS_SMRD][op];
    switch (op)
    {
        case 0x00u: count = 1u; break;
        case 0x01u: count = 2u; break;
        case 0x02u: count = 4u; break;
        case 0x03u: count = 8u; break;
        case 0x08u: count = 1u; break;
        case 0x09u: count = 2u; break;
        case 0x0Au: count = 4u; break;
        default:
            return vm_fail(vm, "unsupported SMRD opcode 0x%x at PC %u",
                           op, vm->Pc);
    }
    if (destination + count > GCN2_SEM_MAX_SGPRS ||
        base + (op >= 0x08u ? 4u : 2u) > GCN2_SEM_MAX_SGPRS)
        return vm_fail(vm, "SMRD register range out of bounds at PC %u",
                       vm->Pc);
    address_offset = immediate ? offset_source * 4u
                               : read_scalar32(vm, offset_source, 0u);
    if (op < 0x08u)
        address = read_scalar64(vm, base) + address_offset;
    else
    {
        uint64_t descriptor_base =
            (uint64_t)vm->Sgprs[base] |
            ((uint64_t)(vm->Sgprs[base + 1u] & 0xffffu) << 32);
        address = descriptor_base + read_scalar32(vm, GCN_SRC_ZERO, 0u) + address_offset;
    }
    for (i = 0; i < count; ++i)
        if (mem_load_u32(vm, address + i * 4u, &vm->Sgprs[destination + i]))
            return -1;
    return 0;
}

static int
execute_vintrp(GCN2_SEM_VM *vm, uint32_t dw0)
{
    uint32_t destination = (dw0 >> 18) & 0xffu;
    uint32_t op = (dw0 >> 16) & 3u;
    uint32_t attr = (dw0 >> 10) & 0x3fu;
    uint32_t channel = (dw0 >> 8) & 3u;
    uint32_t source = dw0 & 0xffu;
    uint32_t lane;

    ++vm->InstructionCounts[GCN2_CLASS_VINTRP][op];
    if (attr >= GCN2_SEM_MAX_EXPORTS)
        return vm_fail(vm, "VINTRP attribute %u out of range", attr);
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
    {
        if (!lane_active(vm, lane))
            continue;
        switch (op)
        {
            case 0u:
            {
                float p0 = as_f32(
                    vm->InterpPlane[attr][channel][0][lane]);
                float p1 = as_f32(
                    vm->InterpPlane[attr][channel][1][lane]);
                vm->Vgprs[destination][lane] = as_u32(
                    p0 + as_f32(vm->Vgprs[source][lane]) * (p1 - p0));
                break;
            }
            case 1u:
            {
                float p0 = as_f32(
                    vm->InterpPlane[attr][channel][0][lane]);
                float p2 = as_f32(
                    vm->InterpPlane[attr][channel][2][lane]);
                vm->Vgprs[destination][lane] = as_u32(
                    as_f32(vm->Vgprs[destination][lane]) +
                    as_f32(vm->Vgprs[source][lane]) * (p2 - p0));
                break;
            }
            case 2u:
                vm->Vgprs[destination][lane] =
                    vm->InterpPlane[attr][channel][0][lane];
                break;
            default:
                return vm_fail(vm, "unsupported VINTRP opcode %u", op);
        }
    }
    return 0;
}

static uint64_t
buffer_address(const GCN2_SEM_VM *vm, uint32_t resource, uint32_t address_lane,
               uint32_t lane, uint32_t index_enable, uint32_t offset_enable,
               uint32_t scalar_offset, uint32_t immediate_offset)
{
    uint64_t base = (uint64_t)vm->Sgprs[resource] |
                    ((uint64_t)(vm->Sgprs[resource + 1u] & 0xffffu) << 32);
    uint64_t address = base + read_scalar32(vm, scalar_offset, 0u) +
                       immediate_offset;
    uint32_t stride = vm->Sgprs[resource + 1u] >> 16;
    uint32_t index = 0;
    uint32_t offset = 0;
    if (index_enable)
        index = vm->Vgprs[address_lane][lane];
    if (offset_enable)
        offset = vm->Vgprs[address_lane + index_enable][lane];
    if (vm->Sgprs[resource + 1u] >> 31)
    {
        /* Swizzled element layout of the CIK ring descriptors. */
        const uint32_t word3 = vm->Sgprs[resource + 3u];
        const uint32_t element = 2u << ((word3 >> 19) & 3u);
        const uint32_t lanes = 8u << ((word3 >> 21) & 3u);

        stride &= 0x3fffu;
        offset += immediate_offset;
        if ((word3 >> 23) & 1u)
            index += lane;
        return base + read_scalar32(vm, scalar_offset, 0u) +
               (uint64_t)(index / lanes) * stride * lanes +
               (uint64_t)(offset / element) * element * lanes +
               (index % lanes) * element + offset % element;
    }
    if (index_enable && stride)
        address += (uint64_t)index * stride;
    address += offset;
    return address;
}

static uint32_t
atomic_result(uint32_t op, uint32_t old_value, uint32_t data, uint32_t data1)
{
    switch (op)
    {
        case 0x30u: return data;
        case 0x31u: return old_value == data ? data1 : old_value;
        case 0x32u: return old_value + data;
        case 0x35u: return u32_to_i32(old_value) < u32_to_i32(data) ? old_value : data;
        case 0x36u: return old_value < data ? old_value : data;
        case 0x37u: return u32_to_i32(old_value) > u32_to_i32(data) ? old_value : data;
        case 0x38u: return old_value > data ? old_value : data;
        case 0x39u: return old_value & data;
        case 0x3Au: return old_value | data;
        case 0x3Bu: return old_value ^ data;
        default: return old_value;
    }
}

static int
execute_mubuf(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t dw1)
{
    uint32_t op = (dw0 >> 18) & 0x7fu;
    uint32_t glc = (dw0 >> 14) & 1u;
    uint32_t index_enable = (dw0 >> 13) & 1u;
    uint32_t offset_enable = (dw0 >> 12) & 1u;
    uint32_t immediate_offset = dw0 & 0xfffu;
    uint32_t scalar_offset = (dw1 >> 24) & 0xffu;
    uint32_t resource = ((dw1 >> 16) & 0x1fu) << 2;
    uint32_t data = (dw1 >> 8) & 0xffu;
    uint32_t address = dw1 & 0xffu;
    uint32_t count = 1u, lane, i;
    int store = 0, atomic = 0;

    ++vm->InstructionCounts[GCN2_CLASS_MUBUF][op];
    if (op == 0x71u)
        return 0;
    switch (op)
    {
        case 0x03u: count = 4u; break;
        case 0x04u: store = 1; count = 1u; break;
        case 0x07u: store = 1; count = 4u; break;
        case 0x08u:
        case 0x0Au:
        case 0x0Cu: break;
        case 0x0Du:
            count = 2u;
            break;
        case 0x0Eu:
            count = 4u;
            break;
        case 0x0Fu:
            count = 3u;
            break;
        case 0x1Cu:
            store = 1;
            break;
        case 0x1Du:
            store = 1;
            count = 2u;
            break;
        case 0x1Eu:
            store = 1;
            count = 4u;
            break;
        case 0x1Fu:
            store = 1;
            count = 3u;
            break;
        case 0x30u:
        case 0x32u:
        case 0x35u:
        case 0x36u:
        case 0x37u:
        case 0x38u:
        case 0x39u:
        case 0x3Au:
        case 0x3Bu:
            atomic = 1;
            break;
        case 0x31u:
            atomic = 1;
            count = 2u;
            break;
        default:
            return vm_fail(vm, "unsupported MUBUF opcode 0x%x at PC %u",
                           op, vm->Pc);
    }
    if (resource + 4u > GCN2_SEM_MAX_SGPRS ||
        data + count > GCN2_SEM_MAX_VGPRS)
        return vm_fail(vm, "MUBUF register range out of bounds at PC %u",
                       vm->Pc);
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
    {
        uint64_t address64;
        if (!lane_active(vm, lane))
            continue;
        address64 = buffer_address(vm, resource, address, lane, index_enable,
                                   offset_enable, scalar_offset,
                                   immediate_offset);
        if (store)
        {
            for (i = 0; i < count; ++i)
                if (mem_store_u32(vm, address64 + i * 4u,
                                  vm->Vgprs[data + i][lane]))
                    return -1;
        }
        else if (atomic)
        {
            uint32_t old_value;
            if (mem_load_u32(vm, address64, &old_value))
                return -1;
            if (op == 0x31u)
            {
                uint32_t compare = vm->Vgprs[data][lane];
                uint32_t replace = vm->Vgprs[data + 1u][lane];
                if (mem_store_u32(vm, address64,
                                  atomic_result(op, old_value,
                                                compare, replace)))
                    return -1;
            }
            else if (mem_store_u32(vm, address64,
                                   atomic_result(op, old_value,
                                                 vm->Vgprs[data][lane], 0u)))
                return -1;
            if (glc)
                vm->Vgprs[data][lane] = old_value;
        }
        else if (op == 0x08u)
        {
            uint8_t *bytes;
            if (mem_access(vm, address64, 1u, 0, &bytes))
                return -1;
            vm->Vgprs[data][lane] = bytes[0];
        }
        else if (op == 0x0Au)
        {
            uint8_t *bytes;
            if (mem_access(vm, address64, 2u, 0, &bytes))
                return -1;
            vm->Vgprs[data][lane] = (uint32_t)bytes[0] |
                                    ((uint32_t)bytes[1] << 8);
        }
        else
            for (i = 0; i < count; ++i)
                if (mem_load_u32(vm, address64 + i * 4u,
                                 &vm->Vgprs[data + i][lane]))
                    return -1;
    }
    return 0;
}

static int
ds_load(GCN2_SEM_VM *vm, uint32_t address, uint32_t *value)
{
    if ((uint64_t)address + 4u > GCN2_SEM_LDS_BYTES)
        return vm_fail(vm, "LDS access 0x%x out of range", address);
    memcpy(value, vm->Lds + address, sizeof(*value));
    return 0;
}

static int
ds_store(GCN2_SEM_VM *vm, uint32_t address, uint32_t value)
{
    if ((uint64_t)address + 4u > GCN2_SEM_LDS_BYTES)
        return vm_fail(vm, "LDS access 0x%x out of range", address);
    memcpy(vm->Lds + address, &value, sizeof(value));
    return 0;
}

static int
execute_ds(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t dw1)
{
    uint32_t op = (dw0 >> 18) & 0xffu;
    uint32_t offset = dw0 & 0xffffu;
    uint32_t destination = (dw1 >> 24) & 0xffu;
    uint32_t data1 = (dw1 >> 16) & 0xffu;
    uint32_t data0 = (dw1 >> 8) & 0xffu;
    uint32_t address = dw1 & 0xffu;
    uint32_t lane;

    ++vm->InstructionCounts[GCN2_CLASS_DS][op];
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
    {
        uint32_t old_value = 0u, new_value = 0u, addr;
        int return_value = 0, compare = 0;
        if (!lane_active(vm, lane))
            continue;
        addr = vm->Vgprs[address][lane] + offset;
        switch (op)
        {
            case 0x0Du:
                if (ds_store(vm, addr, vm->Vgprs[data0][lane]))
                    return -1;
                continue;
            case 0x36u:
                if (ds_load(vm, addr, &vm->Vgprs[destination][lane]))
                    return -1;
                continue;
            case 0x35u:
                if (!(offset & 0x8000u))
                    return vm_fail(vm, "unsupported DS swizzle mode 0x%x",
                                   offset);
                vm->Vgprs[destination][lane] =
                    vm->Vgprs[address][
                        (lane & ~3u) |
                        ((offset >> (2u * (lane & 3u))) & 3u)];
                continue;
            case 0x00u: old_value = 0u; break;
            case 0x05u:
            case 0x06u:
            case 0x07u:
            case 0x08u:
            case 0x09u:
            case 0x0Au:
            case 0x0Bu: break;
            case 0x10u: compare = 1; break;
            case 0x20u:
            case 0x25u:
            case 0x26u:
            case 0x27u:
            case 0x28u:
            case 0x29u:
            case 0x2Au:
            case 0x2Bu:
            case 0x2Du:
            case 0x30u:
                return_value = 1;
                if (op == 0x30u)
                    compare = 1;
                break;
            default:
                return vm_fail(vm, "unsupported DS opcode 0x%x at PC %u",
                               op, vm->Pc);
        }
        if (ds_load(vm, addr, &old_value))
            return -1;
        switch (op & 0x1fu)
        {
            case 0x00u:
            case 0x20u:
                new_value = old_value + vm->Vgprs[data0][lane];
                break;
            case 0x05u:
            case 0x25u:
                new_value = u32_to_i32(old_value) < u32_to_i32(vm->Vgprs[data0][lane])
                    ? old_value : vm->Vgprs[data0][lane];
                break;
            case 0x06u:
            case 0x26u:
                new_value = u32_to_i32(old_value) > u32_to_i32(vm->Vgprs[data0][lane])
                    ? old_value : vm->Vgprs[data0][lane];
                break;
            case 0x07u:
            case 0x27u:
                new_value = old_value < vm->Vgprs[data0][lane]
                    ? old_value : vm->Vgprs[data0][lane];
                break;
            case 0x08u:
            case 0x28u:
                new_value = old_value > vm->Vgprs[data0][lane]
                    ? old_value : vm->Vgprs[data0][lane];
                break;
            case 0x09u:
            case 0x29u:
                new_value = old_value & vm->Vgprs[data0][lane];
                break;
            case 0x0Au:
            case 0x2Au:
                new_value = old_value | vm->Vgprs[data0][lane];
                break;
            case 0x0Bu:
            case 0x2Bu:
                new_value = old_value ^ vm->Vgprs[data0][lane];
                break;
            case 0x0Du:
            case 0x2Du:
                new_value = vm->Vgprs[data0][lane];
                break;
            case 0x10u:
            case 0x30u:
                new_value = compare &&
                            old_value == vm->Vgprs[data0][lane]
                    ? vm->Vgprs[data1][lane] : old_value;
                break;
            default:
                return vm_fail(vm, "unmapped DS atomic operation 0x%x", op);
        }
        if (return_value)
            vm->Vgprs[destination][lane] = old_value;
        if (ds_store(vm, addr, new_value))
            return -1;
    }
    return 0;
}

static uint32_t
image_bytes_per_pixel(uint32_t data_format)
{
    switch (data_format)
    {
        case 0x01u:
        case 0x02u:
            return 1u + (data_format == 0x02u);
        case 0x03u:
            return 2u;
        case 0x04u:
            return 4u;
        case 0x05u:
            return 4u;
        case 0x06u:
            return 4u;
        case 0x09u:
            return 4u;
        case 0x0Au:
            return 4u;
        case 0x0Bu:
            return 8u;
        case 0x0Cu:
            return 8u;
        case 0x0Eu:
            return 16u;
        default:
            return 0u;
    }
}

static uint64_t
image_base(const GCN2_SEM_VM *vm, uint32_t resource)
{
    return ((uint64_t)vm->Sgprs[resource] << 8) |
           ((uint64_t)(vm->Sgprs[resource + 1u] & 0xffu) << 40);
}

static uint32_t
select_image_component(uint32_t selector, const uint32_t value[4])
{
    switch (selector)
    {
        case 0u: return 0u;
        case 1u: return 0x3f800000u;
        case 4u: return value[0];
        case 5u: return value[1];
        case 6u: return value[2];
        case 7u: return value[3];
        default: return 0u;
    }
}

static int
image_read_texel(GCN2_SEM_VM *vm, uint32_t resource, uint32_t x,
                 uint32_t y, float result[4])
{
    uint32_t data_format =
        (vm->Sgprs[resource + 1u] >> 20) & 0x3fu;
    uint32_t number_format =
        (vm->Sgprs[resource + 1u] >> 26) & 7u;
    uint32_t bytes = image_bytes_per_pixel(data_format);
    uint32_t width = (vm->Sgprs[resource + 2u] & 0x3fffu) + 1u;
    uint32_t pitch = ((vm->Sgprs[resource + 4u] >> 13) & 0x3fffu) + 1u;
    uint32_t raw[4] = {0};
    uint32_t selected[4];
    uint64_t address;
    uint8_t *memory;
    uint32_t component;

    if (!bytes || x >= width)
        return vm_fail(vm, "invalid or out-of-range T# access");
    address = image_base(vm, resource) + ((uint64_t)y * pitch + x) * bytes;
    if (mem_access(vm, address, bytes, 0, &memory))
        return -1;
    if (bytes == 4u && (data_format == 0x09u || data_format == 0x0au))
    {
        uint32_t packed = 0;
        if (data_format == 0x0Au)
        {
            memcpy(&packed, memory, sizeof(packed));
            for (component = 0; component < 4u; ++component)
            {
                uint32_t channel = (packed >> (component * 8u)) & 0xffu;
                raw[component] = number_format == 4u
                    ? channel
                    : as_u32(number_format == 0u
                        ? (float)channel / 255.0f
                        : ((float)(int8_t)channel / 127.0f));
            }
        }
        else
            return vm_fail(vm, "2:10:10:10 semantic decode not implemented");
    }
    else if (bytes <= 8u && (data_format == 0x04u))
    {
        memcpy(raw, memory, 4u);
        raw[1] = raw[2] = 0u;
        raw[3] = 0x3f800000u;
    }
    else if (data_format == 0x0Bu && bytes == 8u)
        memcpy(raw, memory, 8u);
    else if (data_format == 0x0Eu && bytes == 16u)
        memcpy(raw, memory, 16u);
    else
        return vm_fail(vm, "unsupported T# data format 0x%x", data_format);
    for (component = 0; component < 4u; ++component)
    {
        uint32_t selector = (vm->Sgprs[resource + 3u] >>
                            (component * 3u)) & 7u;
        selected[component] =
            select_image_component(selector, raw);
        result[component] =
            number_format == 0u || number_format == 1u ||
            number_format == 7u
                ? as_f32(selected[component])
                : (float)(number_format == 4u
                    ? (int64_t)(uint64_t)selected[component]
                    : (int64_t)u32_to_i32(selected[component]));
    }
    return 0;
}

static int
image_write_texel(GCN2_SEM_VM *vm, uint32_t resource, uint32_t x,
                  uint32_t y, const uint32_t values[4], uint32_t dmask)
{
    uint32_t data_format =
        (vm->Sgprs[resource + 1u] >> 20) & 0x3fu;
    uint32_t bytes = image_bytes_per_pixel(data_format);
    uint32_t width = (vm->Sgprs[resource + 2u] & 0x3fffu) + 1u;
    uint32_t pitch = ((vm->Sgprs[resource + 4u] >> 13) & 0x3fffu) + 1u;
    uint8_t *memory;
    uint64_t address;
    uint32_t component, next = 0;

    if (!bytes || x >= width || (data_format != 0x04u &&
                                data_format != 0x0Bu &&
                                data_format != 0x0Eu))
        return vm_fail(vm, "unsupported T# store format 0x%x", data_format);
    address = image_base(vm, resource) + ((uint64_t)y * pitch + x) * bytes;
    if (mem_access(vm, address, bytes, 1, &memory))
        return -1;
    for (component = 0; component < 4u; ++component)
        if (dmask & (1u << component))
        {
            memcpy(memory + component * 4u, &values[next++],
                   sizeof(uint32_t));
        }
    return 0;
}

static int
image_sample_texel(GCN2_SEM_VM *vm, uint32_t resource, uint32_t sampler,
                   uint32_t x_bits, uint32_t y_bits, int unnormalized,
                   float output[4])
{
    uint32_t width = (vm->Sgprs[resource + 2u] & 0x3fffu) + 1u;
    uint32_t height = ((vm->Sgprs[resource + 2u] >> 14) & 0x3fffu) + 1u;
    uint32_t clamp_x = vm->Sgprs[sampler] & 7u;
    uint32_t clamp_y = (vm->Sgprs[sampler] >> 3) & 7u;
    uint32_t filter_mag = (vm->Sgprs[sampler + 2u] >> 20) & 3u;
    float u = as_f32(x_bits), v = as_f32(y_bits);
    float sample_u = unnormalized ? u : u * (float)width;
    float sample_v = unnormalized ? v : v * (float)height;
    int base_x, base_y;
    float fraction_x, fraction_y;
    float p00[4], p10[4], p01[4], p11[4];
    uint32_t channel;

    if (filter_mag == 0u)
    {
        base_x = (int)floorf(sample_u);
        base_y = (int)floorf(sample_v);
        fraction_x = fraction_y = 0.0f;
    }
    else
    {
        base_x = (int)floorf(sample_u - 0.5f);
        base_y = (int)floorf(sample_v - 0.5f);
        fraction_x = sample_u - 0.5f - (float)base_x;
        fraction_y = sample_v - 0.5f - (float)base_y;
    }
    for (channel = 0; channel < 4u; ++channel)
    {
        int x0 = base_x, x1 = base_x + 1;
        int y0 = base_y, y1 = base_y + 1;
        if (clamp_x == 0u)
        {
            x0 = (x0 % (int)width + (int)width) % (int)width;
            x1 = (x1 % (int)width + (int)width) % (int)width;
        }
        else
        {
            if (x0 < 0) x0 = 0;
            if (x0 >= (int)width) x0 = (int)width - 1;
            if (x1 < 0) x1 = 0;
            if (x1 >= (int)width) x1 = (int)width - 1;
        }
        if (clamp_y == 0u)
        {
            y0 = (y0 % (int)height + (int)height) % (int)height;
            y1 = (y1 % (int)height + (int)height) % (int)height;
        }
        else
        {
            if (y0 < 0) y0 = 0;
            if (y0 >= (int)height) y0 = (int)height - 1;
            if (y1 < 0) y1 = 0;
            if (y1 >= (int)height) y1 = (int)height - 1;
        }
        if (image_read_texel(vm, resource, (uint32_t)x0, (uint32_t)y0, p00) ||
            image_read_texel(vm, resource, (uint32_t)x1, (uint32_t)y0, p10) ||
            image_read_texel(vm, resource, (uint32_t)x0, (uint32_t)y1, p01) ||
            image_read_texel(vm, resource, (uint32_t)x1, (uint32_t)y1, p11))
            return -1;
        output[channel] =
            filter_mag == 0u ? p00[channel] :
            ((1.0f - fraction_y) *
                ((1.0f - fraction_x) * p00[channel] +
                 fraction_x * p10[channel]) +
             fraction_y *
                ((1.0f - fraction_x) * p01[channel] +
                 fraction_x * p11[channel]));
    }
    return 0;
}

static int
execute_mimg(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t dw1)
{
    uint32_t op = (dw0 >> 18) & 0x7fu;
    uint32_t da = (dw0 >> 14) & 1u;
    uint32_t glc = (dw0 >> 13) & 1u;
    uint32_t unnormalized = (dw0 >> 12) & 1u;
    uint32_t dmask = (dw0 >> 8) & 0xfu;
    uint32_t sampler = ((dw1 >> 21) & 0x1fu) << 2;
    uint32_t resource = ((dw1 >> 16) & 0x1fu) << 2;
    uint32_t data = (dw1 >> 8) & 0xffu;
    uint32_t address = dw1 & 0xffu;
    uint32_t lane, component, next;
    int sampled = op >= 0x20u && op != 0x60u;
    int atomic = op >= 0x0fu && op <= 0x1au;
    int store = op == 0x08u;

    ++vm->InstructionCounts[GCN2_CLASS_MIMG][op];
    if (resource + 8u > GCN2_SEM_MAX_SGPRS ||
        data + (dmask ? popcount_u32(dmask) : 1u) >
            GCN2_SEM_MAX_VGPRS)
        return vm_fail(vm, "MIMG register range out of bounds at PC %u",
                       vm->Pc);
    if (!(vm->Sgprs[resource + 3u] >> 31)) /* GFX7 can hang. */
        return vm_fail(vm, "MIMG descriptor without an image type at PC %u", vm->Pc);
    /* SAMPLE, SAMPLE_L and SAMPLE_LZ. Images have one level, so the LOD has no effect. */
    if (sampled && op != 0x20u && op != 0x24u && op != 0x27u)
        return vm_fail(vm, "unsupported MIMG sampling opcode 0x%x at PC %u",
                       op, vm->Pc);
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
    {
        float sampled_value[4] = {0};
        float texel[4] = {0};
        uint32_t x = vm->Vgprs[address][lane];
        uint32_t y = vm->Vgprs[address + 1u][lane];
        uint32_t number_format =
            (vm->Sgprs[resource + 1u] >> 26) & 7u;
        if (!lane_active(vm, lane))
            continue;
        if (sampled)
        {
            if (image_sample_texel(vm, resource, sampler, x, y,
                                   unnormalized != 0u, sampled_value))
                return -1;
            next = 0;
            for (component = 0; component < 4u; ++component)
            {
                if (!(dmask & (1u << component)))
                    continue;
                vm->Vgprs[data + next++][lane] =
                    as_u32(sampled_value[component]);
            }
        }
        else if (op == 0u || op == 1u || store)
        {
            uint32_t width = (vm->Sgprs[resource + 2u] & 0x3fffu) + 1u;
            if (x >= width)
                continue;
            /* The slices of a linear volume follow each other without a gap. */
            if (op == 0u && vm->Sgprs[resource + 3u] >> 28 == 10u)
                y += vm->Vgprs[address + 2u][lane] * (((vm->Sgprs[resource + 2u] >> 14) & 0x3fffu) + 1u);
            /* LOAD_MIP: the level follows x and y. Images have one level. */
            if (op == 1u && vm->Vgprs[address + 2u][lane])
                return vm_fail(vm, "unsupported mip level at PC %u", vm->Pc);
            if (store)
            {
                uint32_t values[4] = {0};
                next = 0;
                for (component = 0; component < 4u; ++component)
                    if (dmask & (1u << component))
                    {
                        values[next] = vm->Vgprs[data + next][lane];
                        ++next;
                    }
                if (image_write_texel(vm, resource, x, y, values, dmask))
                    return -1;
            }
            else
            {
                uint32_t data_format =
                    (vm->Sgprs[resource + 1u] >> 20) & 0x3fu;
                if ((number_format == 4u || number_format == 5u) &&
                    data_format == 0x0eu)
                {
                    uint64_t pixel = image_base(vm, resource) +
                        ((uint64_t)y *
                            (((vm->Sgprs[resource + 4u] >> 13) &
                              0x3fffu) + 1u) + x) * 16u;
                    next = 0;
                    for (component = 0; component < 4u; ++component)
                        if (dmask & (1u << component))
                            if (mem_load_u32(
                                    vm, pixel + component * 4u,
                                    &vm->Vgprs[data + next++][lane]))
                                return -1;
                }
                else
                {
                    if (image_read_texel(vm, resource, x, y, texel))
                        return -1;
                    next = 0;
                    for (component = 0; component < 4u; ++component)
                        if (dmask & (1u << component))
                        {
                            vm->Vgprs[data + next++][lane] =
                                as_u32(texel[component]);
                        }
                }
            }
        }
        else if (op == 0x60u)
        {
            vm->Vgprs[data][lane] = 0u;
            if (dmask & 2u)
                vm->Vgprs[data + 1u][lane] = 0u;
        }
        else if (atomic)
        {
            uint32_t old_value, new_value, values[4] = {0};
            uint32_t bytes = image_bytes_per_pixel(
                (vm->Sgprs[resource + 1u] >> 20) & 0x3fu);
            uint64_t base = image_base(vm, resource);
            uint64_t pixel = base +
                ((uint64_t)y *
                    (((vm->Sgprs[resource + 4u] >> 13) & 0x3fffu) + 1u) +
                 x) * bytes;
            if (mem_load_u32(vm, pixel, &old_value))
                return -1;
            values[0] = old_value;
            new_value = atomic_result(op - 0x0fu + 0x30u, old_value,
                                      vm->Vgprs[data][lane],
                                      vm->Vgprs[data + 1u][lane]);
            values[0] = new_value;
            if (mem_store_u32(vm, pixel, values[0]))
                return -1;
            if (glc)
                vm->Vgprs[data][lane] = old_value;
        }
        else
            return vm_fail(vm, "unsupported MIMG semantic opcode 0x%x at PC %u",
                           op, vm->Pc);
        (void)da;
        (void)number_format;
    }
    return 0;
}

static int
execute_exp(GCN2_SEM_VM *vm, uint32_t dw0, uint32_t dw1)
{
    uint32_t target = (dw0 >> 4) & 0x3fu;
    uint32_t enable = dw0 & 0xfu;
    uint32_t compressed = (dw0 >> 10) & 1u;
    uint32_t source[4], lane, component;

    ++vm->InstructionCounts[GCN2_CLASS_EXP][target];
    source[0] = dw1 & 0xffu;
    source[1] = (dw1 >> 8) & 0xffu;
    source[2] = (dw1 >> 16) & 0xffu;
    source[3] = (dw1 >> 24) & 0xffu;
    if (compressed)
    {
        source[3] = source[1];
        source[2] = source[1];
        source[1] = source[0];
    }
    vm->ExportMask[target] |= (uint8_t)enable;
    vm->ExportExec[target] |= vm->Exec;
    for (lane = 0; lane < GCN2_SEM_MAX_LANES; ++lane)
    {
        if (!lane_active(vm, lane))
            continue;
        for (component = 0; component < 4; ++component)
            if (enable & (1u << component))
                vm->Exports[target][lane][component] =
                    vm->Vgprs[source[component]][lane];
    }
    return 0;
}

int
Gcn2SemRun(GCN2_SEM_VM *vm)
{
    uint32_t safety_steps = 0;

    if (!vm->Code || vm->CodeDwords == 0u)
        return vm_fail(vm, "empty GCN2 program");
    if (vm->Pc == 0u && vm->ScratchBytes)
    {
        /* The tests mark unused SGPRs with 0xdead. */
        if (vm->Sgprs[vm->ScratchWaveSgpr] && vm->Sgprs[vm->ScratchWaveSgpr] != 0xdeadu)
            return vm_fail(vm, "s%u has a value besides the scratch offset", vm->ScratchWaveSgpr);
        vm->Sgprs[vm->ScratchWaveSgpr] = vm->ScratchWaveOffset;
        vm->ScratchTable[0] = vm->Sgprs[vm->ScratchTableSgpr];
        vm->ScratchTable[1] = vm->Sgprs[vm->ScratchTableSgpr + 1u];
    }
    vm->AtBarrier = 0;
    while (!vm->Ended && !vm->AtBarrier && vm->Pc < vm->CodeDwords)
    {
        uint32_t dw0 = vm->Code[vm->Pc];
        uint32_t next_pc = vm->Pc + 1u;
        int rc = 0;

        if (++safety_steps > GCN2_SEM_MAX_STEPS)
            return vm_fail(vm, "instruction limit exceeded at PC %u", vm->Pc);
        ++vm->Steps;
        if ((dw0 & 0xff800000u) == 0xbf800000u)
            rc = execute_sopp(vm, dw0, &next_pc);
        else if ((dw0 & 0xff800000u) == 0xbe800000u)
            rc = execute_sop1(vm, dw0, &next_pc);
        else if ((dw0 & 0xc0000000u) == 0x80000000u &&
                 (dw0 & 0xfc000000u) != 0xbc000000u)
            rc = execute_sop2(vm, dw0, &next_pc);
        else if ((dw0 & 0xf8000000u) == 0xc0000000u)
            rc = execute_smrd(vm, dw0);
        else if ((dw0 & 0xfc000000u) == 0xc8000000u)
            rc = execute_vintrp(vm, dw0);
        else if ((dw0 & 0xfe000000u) == 0x7e000000u)
            rc = execute_vop1(vm, dw0, &next_pc);
        else if ((dw0 & 0x80000000u) == 0u &&
                 (dw0 & 0xfc000000u) != 0x7c000000u)
            rc = execute_vop2(vm, dw0, &next_pc);
        else if ((dw0 & 0xfc000000u) == 0xd0000000u)
        {
            if (next_pc >= vm->CodeDwords)
                return vm_fail(vm, "truncated VOP3 at PC %u", vm->Pc);
            rc = execute_vop3(vm, dw0, vm->Code[next_pc++]);
        }
        else if ((dw0 & 0xfc000000u) == 0xd8000000u)
        {
            if (next_pc >= vm->CodeDwords)
                return vm_fail(vm, "truncated DS at PC %u", vm->Pc);
            rc = execute_ds(vm, dw0, vm->Code[next_pc++]);
        }
        else if ((dw0 & 0xfc000000u) == 0xe0000000u)
        {
            if (next_pc >= vm->CodeDwords)
                return vm_fail(vm, "truncated MUBUF at PC %u", vm->Pc);
            rc = execute_mubuf(vm, dw0, vm->Code[next_pc++]);
        }
        else if ((dw0 & 0xfc000000u) == 0xf0000000u)
        {
            if (next_pc >= vm->CodeDwords)
                return vm_fail(vm, "truncated MIMG at PC %u", vm->Pc);
            rc = execute_mimg(vm, dw0, vm->Code[next_pc++]);
        }
        else if ((dw0 & 0xfc000000u) == 0xf8000000u)
        {
            if (next_pc >= vm->CodeDwords)
                return vm_fail(vm, "truncated EXP at PC %u", vm->Pc);
            rc = execute_exp(vm, dw0, vm->Code[next_pc++]);
        }
        else
            rc = vm_fail(vm, "unsupported GFX7 encoding 0x%08x at PC %u",
                         dw0, vm->Pc);
        if (rc)
            return -1;
        if (!vm->Ended)
            vm->Pc = next_pc;
    }
    if (!vm->Ended && !vm->AtBarrier)
        return vm_fail(vm, "program fell off at PC %u without s_endpgm", vm->Pc);
    return 0;
}
