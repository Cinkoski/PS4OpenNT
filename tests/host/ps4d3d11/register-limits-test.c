/*
 * PROJECT:     PS4 OpenNT host tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shaders beyond the VGPR and SGPR budgets against a CPU model
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include "gcn2-program-vm.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LANES           64u
#define MAX_CODE        (1u << 20)
#define MAX_REGISTERS   4096u
#define MAX_ARRAYS      40u
#define OUTPUTS         4u

/* SM4 opcodes. */
enum
{
    OP_AND = 0x01, OP_BREAK = 0x02, OP_BREAKC = 0x03, OP_CASE = 0x06, OP_CONTINUEC = 0x08,
    OP_DEFAULT = 0x0a, OP_ELSE = 0x12, OP_ENDIF = 0x15, OP_ENDLOOP = 0x16, OP_ENDSWITCH = 0x17,
    OP_IADD = 0x1e, OP_IF = 0x1f, OP_IEQ = 0x20, OP_LOOP = 0x30, OP_MOV = 0x36, OP_MOVC = 0x37,
    OP_RET = 0x3e, OP_RETC = 0x3f, OP_SWITCH = 0x4c, OP_ULT = 0x4f, OP_USHR = 0x55, OP_XOR = 0x57
};

enum
{
    REG_TEMP = 0, REG_INPUT = 1, REG_OUTPUT = 2, REG_ARRAY = 3, REG_IMMEDIATE = 4,
    REG_CONSTANTS = 9 /* Immediate constant buffer */
};

typedef struct _OPERAND
{
    uint32_t Type, Index, Element;
    int Relative;             /* Element is relative to RelIndex.RelComp. */
    uint32_t RelIndex, RelComp;
    int RelArray;             /* RelIndex is instead an array, of which r0.w selects the element. */
    uint32_t Mask;            /* Destination */
    uint8_t Swizzle[4];       /* Source */
    uint32_t Value;           /* Immediate */
} OPERAND;

typedef struct _INSTRUCTION
{
    uint32_t Opcode, Count;
    OPERAND Operands[4];
    uint32_t Match;           /* Of a flow instruction: ELSE/ENDIF, ENDLOOP, ENDSWITCH or the start. */
} INSTRUCTION;

typedef struct _ARRAY
{
    uint32_t Count, Components;
} ARRAY;

typedef struct _PROGRAM
{
    INSTRUCTION *Code;
    uint32_t Length, Capacity;
    uint32_t Temps;
    uint32_t Spread;
    ARRAY Arrays[MAX_ARRAYS];
    uint32_t ArrayCount;
    uint32_t Constants;       /* Elements of the immediate constant buffer */
} PROGRAM;

static uint32_t g_Random;
static uint32_t g_Tokens[MAX_CODE];
static uint32_t g_TokenCount;
static uint32_t g_Spread;
static uint32_t g_LongBranches;

static uint32_t
rnd(uint32_t limit)
{
    g_Random ^= g_Random << 13;
    g_Random ^= g_Random >> 17;
    g_Random ^= g_Random << 5;
    return g_Random % limit;
}

static void
fatal(const char *text)
{
    fprintf(stderr, "FAIL: %s\n", text);
    exit(2);
}

static uint32_t
constant(uint32_t element, uint32_t component)
{
    return (element + 1u) * 0x9e3779b1u ^ component * 0x55555555u;
}

/* ----- Program construction ----- */

static OPERAND
dst(uint32_t type, uint32_t index, uint32_t mask)
{
    OPERAND op = {0};
    op.Type = type;
    op.Index = index;
    op.Mask = mask;
    return op;
}

static OPERAND
src(uint32_t type, uint32_t index, uint32_t x, uint32_t y, uint32_t z, uint32_t w)
{
    OPERAND op = {0};
    op.Type = type;
    op.Index = index;
    op.Swizzle[0] = (uint8_t)x;
    op.Swizzle[1] = (uint8_t)y;
    op.Swizzle[2] = (uint8_t)z;
    op.Swizzle[3] = (uint8_t)w;
    return op;
}

static OPERAND
scalar(uint32_t type, uint32_t index, uint32_t component)
{
    return src(type, index, component, component, component, component);
}

static OPERAND
imm(uint32_t value)
{
    OPERAND op = {0};
    op.Type = REG_IMMEDIATE;
    op.Value = value;
    return op;
}

static uint32_t
add(PROGRAM *program, uint32_t opcode, uint32_t count, OPERAND a, OPERAND b, OPERAND c, OPERAND d)
{
    INSTRUCTION *instruction;

    if (program->Length == program->Capacity)
    {
        program->Capacity = program->Capacity ? 2u * program->Capacity : 256u;
        program->Code = realloc(program->Code, program->Capacity * sizeof(*program->Code));
        if (!program->Code)
            fatal("out of memory");
    }
    instruction = &program->Code[program->Length];
    memset(instruction, 0, sizeof(*instruction));
    instruction->Opcode = opcode;
    instruction->Count = count;
    instruction->Operands[0] = a;
    instruction->Operands[1] = b;
    instruction->Operands[2] = c;
    instruction->Operands[3] = d;
    return program->Length++;
}

#define ADD0(p, op)             add(p, op, 0u, imm(0), imm(0), imm(0), imm(0))
#define ADD1(p, op, a)          add(p, op, 1u, a, imm(0), imm(0), imm(0))
#define ADD2(p, op, a, b)       add(p, op, 2u, a, b, imm(0), imm(0))
#define ADD3(p, op, a, b, c)    add(p, op, 3u, a, b, c, imm(0))
#define ADD4(p, op, a, b, c, d) add(p, op, 4u, a, b, c, d)

/* ----- DXBC ----- */

static void
push(uint32_t value)
{
    if (g_TokenCount == MAX_CODE)
        fatal("token buffer overflow");
    g_Tokens[g_TokenCount++] = value;
}

static void
encode_operand(const OPERAND *op, int destination)
{
    uint32_t token;

    if (op->Type == REG_IMMEDIATE)
    {
        push(1u | (REG_IMMEDIATE << 12));
        push(op->Value);
        return;
    }
    token = 2u | (op->Type << 12) | ((op->Type == REG_ARRAY ? 2u : 1u) << 20);
    if (destination)
        token |= op->Mask << 4;
    else
        token |= (1u << 2) | (op->Swizzle[0] << 4) | (op->Swizzle[1] << 6) | (op->Swizzle[2] << 8) |
                 (op->Swizzle[3] << 10);
    if (op->Relative)
        token |= 3u << (op->Type == REG_ARRAY ? 25 : 22); /* IMM32 + relative */
    push(token);
    push(op->Type == REG_TEMP ? op->Index * g_Spread : op->Type == REG_CONSTANTS ? op->Element : op->Index);
    if (op->Type == REG_ARRAY)
    {
        push(op->Element);
    }
    if (op->Relative && op->RelArray)
    {
        push(2u | (2u << 2) | (op->RelComp << 4) | (REG_ARRAY << 12) | (2u << 20) | (3u << 25));
        push(op->RelIndex);
        push(1u); /* x#[r0.w + 1] */
        push(2u | (2u << 2) | (3u << 4) | (REG_TEMP << 12) | (1u << 20));
        push(0u);
    }
    else if (op->Relative)
    {
        push(2u | (2u << 2) | (op->RelComp << 4) | (REG_TEMP << 12) | (1u << 20));
        push(op->RelIndex * g_Spread);
    }
}

static int
first_is_destination(uint32_t opcode)
{
    return opcode != OP_IF && opcode != OP_BREAKC && opcode != OP_CONTINUEC && opcode != OP_SWITCH &&
           opcode != OP_CASE && opcode != OP_RETC;
}

static void
encode(const PROGRAM *program)
{
    uint32_t i, k;

    g_TokenCount = 0u;
    g_Spread = program->Spread;
    push((1u << 16) | 0x40u); /* vs_4_0 */
    push(0u);
    push(0x60u | (4u << 24)); /* dcl_input_sgv v0.x, vertexid */
    push(2u | (1u << 4) | (REG_INPUT << 12) | (1u << 20));
    push(0u);
    push(PS4_SV_VERTEX_ID);
    push(0x67u | (4u << 24)); /* dcl_output_siv o0.xyzw, position */
    push(2u | (15u << 4) | (REG_OUTPUT << 12) | (1u << 20));
    push(0u);
    push(PS4_SV_POSITION);
    for (i = 1u; i <= OUTPUTS; ++i)
    {
        push(0x65u | (3u << 24));
        push(2u | (15u << 4) | (REG_OUTPUT << 12) | (1u << 20));
        push(i);
    }
    if (program->Constants)
    {
        push(0x35u | (3u << 11));
        push(2u + program->Constants * 4u);
        for (i = 0u; i < program->Constants * 4u; ++i)
            push(constant(i / 4u, i % 4u));
    }
    if (program->Temps)
    {
        push(0x68u | (2u << 24));
        push((program->Temps - 1u) * program->Spread + 1u);
    }
    for (i = 0u; i < program->ArrayCount; ++i)
    {
        push(0x69u | (4u << 24));
        push(i);
        push(program->Arrays[i].Count);
        push(program->Arrays[i].Components);
    }
    for (i = 0u; i < program->Length; ++i)
    {
        const INSTRUCTION *instruction = &program->Code[i];
        const uint32_t start = g_TokenCount;

        push(instruction->Opcode | (1u << 18)); /* Conditions test for a nonzero value. */
        for (k = 0u; k < instruction->Count; ++k)
            encode_operand(&instruction->Operands[k], k == 0u && first_is_destination(instruction->Opcode));
        g_Tokens[start] |= (g_TokenCount - start) << 24;
    }
    g_Tokens[1] = g_TokenCount;
}

/* ----- CPU model of one lane ----- */

static uint32_t *model_register(const struct _PROGRAM *program, const struct _OPERAND *op, uint32_t component);

typedef struct _MODEL
{
    uint32_t Temps[MAX_REGISTERS][4];
    uint32_t Outputs[OUTPUTS + 1u][4];
    uint32_t *Arrays[MAX_ARRAYS];
    uint32_t VertexId;
} MODEL;

static MODEL g_Model;

static uint32_t
model_element(const PROGRAM *program, const OPERAND *op)
{
    if (op->Relative && op->RelArray)
    {
        OPERAND index = {0};

        index.Type = REG_ARRAY;
        index.Index = op->RelIndex;
        index.Element = 1u;
        index.Relative = 1;
        index.RelComp = 3u;
        return op->Element + *model_register(program, &index, op->RelComp);
    }
    return op->Element + (op->Relative ? g_Model.Temps[op->RelIndex][op->RelComp] : 0u);
}

static uint32_t *
model_register(const PROGRAM *program, const OPERAND *op, uint32_t component)
{
    if (op->Type == REG_TEMP)
        return &g_Model.Temps[op->Index][component];
    if (op->Type == REG_OUTPUT)
        return &g_Model.Outputs[op->Index][component];
    if (op->Type == REG_ARRAY)
    {
        uint32_t element = model_element(program, op);

        if (element >= program->Arrays[op->Index].Count || component >= program->Arrays[op->Index].Components)
            fatal("the test program leaves an array");
        return &g_Model.Arrays[op->Index][element * 4u + component];
    }
    fatal("unexpected register");
    return NULL;
}

static uint32_t
model_read(const PROGRAM *program, const OPERAND *op, uint32_t channel)
{
    if (op->Type == REG_IMMEDIATE)
        return op->Value;
    if (op->Type == REG_INPUT)
        return g_Model.VertexId;
    if (op->Type == REG_CONSTANTS)
    {
        const uint32_t element = model_element(program, op);

        return element < program->Constants ? constant(element, op->Swizzle[channel]) : 0u;
    }
    return *model_register(program, op, op->Swizzle[channel]);
}

static void
link_flow(PROGRAM *program)
{
    uint32_t stack[256], depth = 0u, i;

    for (i = 0u; i < program->Length; ++i)
        switch (program->Code[i].Opcode)
        {
            case OP_IF: case OP_LOOP: case OP_SWITCH:
                stack[depth++] = i;
                break;
            case OP_ELSE:
                program->Code[stack[depth - 1u]].Match = i;
                stack[depth - 1u] = i;
                break;
            case OP_ENDIF: case OP_ENDLOOP: case OP_ENDSWITCH:
                program->Code[stack[--depth]].Match = i;
                program->Code[i].Match = stack[depth];
                break;
            case OP_BREAK: case OP_BREAKC: case OP_CONTINUEC:
            {
                uint32_t k = depth;

                while (k && !(program->Code[stack[k - 1u]].Opcode == OP_LOOP ||
                              (program->Code[i].Opcode != OP_CONTINUEC &&
                               program->Code[stack[k - 1u]].Opcode == OP_SWITCH)))
                    --k;
                if (!k)
                    fatal("a break has no target");
                program->Code[i].Match = stack[k - 1u];
                break;
            }
        }
    if (depth)
        fatal("unbalanced test program");
}

static void
model_run(const PROGRAM *program, uint32_t vertex_id)
{
    uint32_t pc = 0u, steps = 0u, i;

    memset(g_Model.Temps, 0, sizeof(g_Model.Temps));
    memset(g_Model.Outputs, 0, sizeof(g_Model.Outputs));
    for (i = 0u; i < program->ArrayCount; ++i)
    {
        free(g_Model.Arrays[i]);
        g_Model.Arrays[i] = calloc(program->Arrays[i].Count * 4u, sizeof(uint32_t));
        if (!g_Model.Arrays[i])
            fatal("out of memory");
    }
    g_Model.VertexId = vertex_id;
    while (pc < program->Length)
    {
        const INSTRUCTION *in = &program->Code[pc];
        const OPERAND *op = in->Operands;
        uint32_t results[4], ch;

        if (++steps > 1000000u)
            fatal("the test program does not end");
        switch (in->Opcode)
        {
            case OP_RET:
                return;
            case OP_RETC:
                if (model_read(program, &op[0], 0u))
                    return;
                ++pc;
                continue;
            case OP_IF:
                pc = model_read(program, &op[0], 0u) ? pc + 1u : in->Match + 1u;
                continue;
            case OP_ELSE: /* Reached from the taken branch. */
                pc = in->Match + 1u;
                continue;
            case OP_ENDLOOP:
                pc = in->Match + 1u;
                continue;
            case OP_BREAKC:
                if (!model_read(program, &op[0], 0u))
                {
                    ++pc;
                    continue;
                }
                /* fall through */
            case OP_BREAK:
                pc = program->Code[in->Match].Match + 1u;
                continue;
            case OP_CONTINUEC:
                pc = model_read(program, &op[0], 0u) ? in->Match + 1u : pc + 1u;
                continue;
            case OP_SWITCH:
            {
                const uint32_t value = model_read(program, &op[0], 0u);
                uint32_t nested = 0u, k, target = in->Match + 1u;

                for (k = pc + 1u; k < in->Match; ++k)
                {
                    const INSTRUCTION *label = &program->Code[k];

                    if (label->Opcode == OP_SWITCH)
                        ++nested;
                    else if (label->Opcode == OP_ENDSWITCH)
                        --nested;
                    else if (!nested && label->Opcode == OP_DEFAULT)
                        target = k + 1u;
                    else if (!nested && label->Opcode == OP_CASE && label->Operands[0].Value == value)
                    {
                        target = k + 1u;
                        break;
                    }
                }
                pc = target;
                continue;
            }
            case OP_LOOP: case OP_ENDIF: case OP_ENDSWITCH: case OP_CASE: case OP_DEFAULT:
                ++pc;
                continue;
        }
        for (ch = 0u; ch < 4u; ++ch)
        {
            uint32_t a, b;

            if (!(op[0].Mask & (1u << ch)))
                continue;
            a = model_read(program, &op[1], ch);
            b = in->Count > 2u ? model_read(program, &op[2], ch) : 0u;
            switch (in->Opcode)
            {
                case OP_MOV:  results[ch] = a; break;
                case OP_AND:  results[ch] = a & b; break;
                case OP_XOR:  results[ch] = a ^ b; break;
                case OP_IADD: results[ch] = a + b; break;
                case OP_USHR: results[ch] = a >> (b & 31u); break;
                case OP_IEQ:  results[ch] = a == b ? UINT32_MAX : 0u; break;
                case OP_ULT:  results[ch] = a < b ? UINT32_MAX : 0u; break;
                case OP_MOVC: results[ch] = a ? b : model_read(program, &op[3], ch); break;
                default: fatal("unexpected opcode"); results[ch] = 0u;
            }
        }
        for (ch = 0u; ch < 4u; ++ch)
            if (op[0].Mask & (1u << ch))
                *model_register(program, &op[0], ch) = results[ch];
        ++pc;
    }
}

/* ----- Random programs ----- */

typedef struct _SHAPE
{
    const char *Name;
    uint32_t Temps;
    uint32_t ArrayCount, ArrayElements; /* Total elements of all arrays */
    uint32_t Statements;
    uint32_t Depth;
    int Straight;                       /* One nest of blocks as deep as Depth */
    uint32_t Spread;                    /* The shader calls register n r#[n * Spread]. */
    int Loop;                           /* All statements are in a loop and an if */
} SHAPE;

/* r0 holds the array index, r1 loop counters, r2 conditions. */
#define FIRST_FREE_TEMP 3u

static OPERAND
random_source(const PROGRAM *program)
{
    OPERAND op;

    if (program->ArrayCount && rnd(3u) == 0u)
    {
        const uint32_t array = rnd(program->ArrayCount);
        const uint32_t components = program->Arrays[array].Components;

        op = src(REG_ARRAY, array, rnd(components), rnd(components), rnd(components), rnd(components));
        if (rnd(2u))
        {
            /* r0.w is below 4. */
            op.Relative = 1;
            op.RelComp = 3u;
            op.Element = rnd(program->Arrays[array].Count - 3u);
        }
        else
            op.Element = rnd(program->Arrays[array].Count);
        return op;
    }
    if (rnd(8u) == 0u)
        return imm(rnd(4u) ? rnd(100u) : g_Random);
    return src(REG_TEMP, FIRST_FREE_TEMP + rnd(program->Temps - FIRST_FREE_TEMP), rnd(4u), rnd(4u), rnd(4u), rnd(4u));
}

static OPERAND
random_destination(const PROGRAM *program)
{
    if (program->ArrayCount && rnd(3u) == 0u)
    {
        const uint32_t array = rnd(program->ArrayCount);
        OPERAND op = dst(REG_ARRAY, array, 1u + rnd((1u << program->Arrays[array].Components) - 1u));

        op.Element = rnd(program->Arrays[array].Count - 3u);
        if (rnd(2u))
        {
            op.Relative = 1;
            op.RelComp = 3u;
        }
        return op;
    }
    return dst(REG_TEMP, FIRST_FREE_TEMP + rnd(program->Temps - FIRST_FREE_TEMP), 1u + rnd(15u));
}

static void
random_alu(PROGRAM *program)
{
    static const uint32_t opcodes[] = {OP_MOV, OP_AND, OP_XOR, OP_XOR, OP_IADD, OP_IADD, OP_USHR,
                                       OP_IEQ, OP_ULT, OP_MOVC};
    const uint32_t opcode = opcodes[rnd(sizeof(opcodes) / sizeof(opcodes[0]))];
    const OPERAND destination = random_destination(program);
    const OPERAND a = random_source(program), b = random_source(program), c = random_source(program);

    add(program, opcode, opcode == OP_MOV ? 2u : opcode == OP_MOVC ? 4u : 3u, destination, a, b, c);
    if (rnd(4u) == 0u)
        ADD3(program, OP_AND, dst(REG_TEMP, 0u, 8u), random_source(program), imm(3u));
}

/* A condition in r2.x that differs between lanes. */
static void
random_condition(PROGRAM *program)
{
    ADD3(program, OP_USHR, dst(REG_TEMP, 2u, 1u), scalar(REG_INPUT, 0u, 0u), imm(rnd(6u)));
    ADD3(program, OP_XOR, dst(REG_TEMP, 2u, 1u), scalar(REG_TEMP, 2u, 0u), random_source(program));
    ADD3(program, OP_AND, dst(REG_TEMP, 2u, 1u), scalar(REG_TEMP, 2u, 0u), imm(1u + rnd(3u)));
}

static void random_block(PROGRAM *program, const SHAPE *shape, uint32_t depth, uint32_t loops, uint32_t statements);

static void
random_flow(PROGRAM *program, const SHAPE *shape, uint32_t depth, uint32_t loops, uint32_t statements)
{
    uint32_t kind = rnd(3u), i;

    /* r1 has a counter for four nested loops. */
    if (kind == 1u && loops == 4u)
        kind = 0u;
    if (kind == 0u)
    {
        const int has_else = rnd(2u) != 0u;

        random_condition(program);
        ADD1(program, OP_IF, scalar(REG_TEMP, 2u, 0u));
        random_block(program, shape, depth + 1u, loops, statements);
        if (has_else)
        {
            ADD0(program, OP_ELSE);
            random_block(program, shape, shape->Straight ? shape->Depth : depth + 1u, loops, 2u);
        }
        ADD0(program, OP_ENDIF);
    }
    else if (kind == 1u)
    {
        const uint32_t counter = 1u << loops;

        ADD2(program, OP_MOV, dst(REG_TEMP, 1u, counter), imm(0u));
        ADD0(program, OP_LOOP);
        ADD3(program, OP_ULT, dst(REG_TEMP, 2u, 1u), imm(shape->Straight ? 1u : 2u), scalar(REG_TEMP, 1u, loops));
        ADD1(program, OP_BREAKC, scalar(REG_TEMP, 2u, 0u));
        ADD3(program, OP_IADD, dst(REG_TEMP, 1u, counter), scalar(REG_TEMP, 1u, loops), imm(1u));
        random_block(program, shape, depth + 1u, loops + 1u, statements);
        random_condition(program);
        ADD1(program, rnd(2u) ? OP_CONTINUEC : OP_BREAKC, scalar(REG_TEMP, 2u, 0u));
        random_alu(program);
        ADD0(program, OP_ENDLOOP);
    }
    else
    {
        const uint32_t deep = rnd(3u);

        random_condition(program);
        ADD1(program, OP_SWITCH, scalar(REG_TEMP, 2u, 0u));
        for (i = 0u; i < 3u; ++i)
        {
            if (i == 1u)
                ADD0(program, OP_DEFAULT);
            else
                ADD1(program, OP_CASE, imm(i));
            random_block(program, shape, shape->Straight && i != deep ? shape->Depth : depth + 1u, loops,
                         shape->Straight && i != deep ? 1u : statements);
            ADD0(program, OP_BREAK);
        }
        ADD0(program, OP_ENDSWITCH);
    }
}

static void
random_block(PROGRAM *program, const SHAPE *shape, uint32_t depth, uint32_t loops, uint32_t statements)
{
    uint32_t i;

    if (shape->Straight)
    {
        random_alu(program);
        if (depth < shape->Depth)
            random_flow(program, shape, depth, loops, statements);
        random_alu(program);
        return;
    }
    for (i = 0u; i < statements; ++i)
        if (depth < shape->Depth && rnd(4u) == 0u)
            random_flow(program, shape, depth, loops, statements / 2u + 1u);
        else
            random_alu(program);
}

static void
random_program(PROGRAM *program, const SHAPE *shape)
{
    uint32_t i, ch;

    program->Length = 0u;
    program->Temps = shape->Temps;
    program->Spread = shape->Spread;
    program->ArrayCount = shape->ArrayCount;
    program->Constants = 0u;
    for (i = 0u; i < shape->ArrayCount; ++i)
    {
        program->Arrays[i].Count = shape->ArrayElements / shape->ArrayCount;
        program->Arrays[i].Components = 1u + (i + 3u) % 4u;
    }
    /* Every register gets a value of its own and reaches an output. */
    ADD2(program, OP_MOV, dst(REG_TEMP, 0u, 15u), scalar(REG_INPUT, 0u, 0u));
    ADD3(program, OP_AND, dst(REG_TEMP, 0u, 8u), scalar(REG_TEMP, 0u, 0u), imm(3u));
    ADD2(program, OP_MOV, dst(REG_TEMP, 1u, 15u), imm(0u));
    ADD2(program, OP_MOV, dst(REG_TEMP, 2u, 15u), imm(0u));
    for (i = FIRST_FREE_TEMP; i < program->Temps; ++i)
    {
        for (ch = 0u; ch < 4u; ++ch)
            ADD3(program, OP_IADD, dst(REG_TEMP, i, 1u << ch), scalar(REG_INPUT, 0u, 0u),
                 imm(i * 0x01010101u * (ch + 1u)));
    }
    for (i = 0u; i < program->ArrayCount; ++i)
    {
        uint32_t element;

        for (element = 0u; element < program->Arrays[i].Count; ++element)
        {
            OPERAND op = dst(REG_ARRAY, i, (1u << program->Arrays[i].Components) - 1u);

            op.Element = element;
            ADD3(program, OP_XOR, op, scalar(REG_INPUT, 0u, 0u), imm((i << 24) + element * 0x10203u));
        }
    }
    if (shape->Loop)
    {
        ADD0(program, OP_LOOP);
        ADD3(program, OP_ULT, dst(REG_TEMP, 2u, 1u), imm(1u), scalar(REG_TEMP, 1u, 0u));
        ADD1(program, OP_BREAKC, scalar(REG_TEMP, 2u, 0u));
        ADD3(program, OP_IADD, dst(REG_TEMP, 1u, 1u), scalar(REG_TEMP, 1u, 0u), imm(1u));
        random_condition(program);
        ADD1(program, OP_IF, scalar(REG_TEMP, 2u, 0u));
    }
    random_block(program, shape, 0u, 0u, shape->Statements);
    if (shape->Loop)
    {
        ADD0(program, OP_ENDIF);
        ADD0(program, OP_ENDLOOP);
    }
    for (i = 1u; i <= OUTPUTS; ++i)
        ADD2(program, OP_MOV, dst(REG_OUTPUT, i, 15u), imm(i));
    ADD2(program, OP_MOV, dst(REG_OUTPUT, 0u, 15u), imm(0u));
    for (i = 0u; i < program->Temps; ++i)
    {
        const uint32_t output = 1u + i % OUTPUTS;

        ADD3(program, OP_IADD, dst(REG_TEMP, 2u, 15u), src(REG_TEMP, 2u, 1u, 2u, 3u, 0u), src(REG_TEMP, i, 0u, 1u, 2u, 3u));
        if (i % 16u == 15u || i + 1u == program->Temps)
            ADD2(program, OP_MOV, dst(REG_OUTPUT, output, 15u), src(REG_TEMP, 2u, 0u, 1u, 2u, 3u));
    }
    for (i = 0u; i < program->ArrayCount; ++i)
    {
        const uint32_t last = program->Arrays[i].Components - 1u;
        uint32_t element;

        for (element = 0u; element < program->Arrays[i].Count; ++element)
        {
            OPERAND op = src(REG_ARRAY, i, 0u, last / 2u, last, last);

            op.Element = element;
            ADD3(program, OP_IADD, dst(REG_TEMP, 2u, 15u), src(REG_TEMP, 2u, 1u, 2u, 3u, 0u), op);
        }
    }
    ADD2(program, OP_MOV, dst(REG_OUTPUT, OUTPUTS, 15u), src(REG_TEMP, 2u, 0u, 1u, 2u, 3u));
    ADD0(program, OP_RET);
    link_flow(program);
}

/* x#[x#[r0.w + 1].y + n] as source and destination, and relative indices into an
 * immediate constant buffer, some of them out of range. */
static void
index_program(PROGRAM *program, uint32_t constants)
{
    OPERAND op;
    uint32_t i;

    program->Length = 0u;
    program->Temps = 4u;
    program->Spread = 1u;
    program->ArrayCount = 2u;
    program->Arrays[0].Count = 5u;
    program->Arrays[0].Components = 2u;
    program->Arrays[1].Count = 9u;
    program->Arrays[1].Components = 4u;
    program->Constants = constants;
    ADD3(program, OP_AND, dst(REG_TEMP, 0u, 8u), scalar(REG_INPUT, 0u, 0u), imm(3u));
    ADD3(program, OP_IADD, dst(REG_TEMP, 0u, 1u), scalar(REG_INPUT, 0u, 0u), imm(constants - 60u));
    for (i = 0u; i < 5u; ++i)
    {
        op = dst(REG_ARRAY, 0u, 3u);
        op.Element = i;
        ADD3(program, OP_USHR, dst(REG_TEMP, 1u, 1u), scalar(REG_INPUT, 0u, 0u), imm(i));
        ADD3(program, OP_AND, op, scalar(REG_TEMP, 1u, 0u), imm(3u));
    }
    for (i = 0u; i < 9u; ++i)
    {
        op = dst(REG_ARRAY, 1u, 15u);
        op.Element = i;
        ADD3(program, OP_XOR, op, scalar(REG_INPUT, 0u, 0u), imm(i * 0x1010u));
    }
    op = dst(REG_ARRAY, 1u, 6u);
    op.Element = 4u;
    op.Relative = 1;
    op.RelArray = 1;
    ADD2(program, OP_MOV, op, scalar(REG_INPUT, 0u, 0u));
    op = src(REG_ARRAY, 1u, 3u, 2u, 1u, 0u);
    op.Element = 5u;
    op.Relative = 1;
    op.RelComp = 1u;
    op.RelArray = 1;
    ADD2(program, OP_MOV, dst(REG_OUTPUT, 1u, 15u), op);
    op.Element = 1u;
    ADD3(program, OP_XOR, dst(REG_OUTPUT, 2u, 15u), op, src(REG_TEMP, 0u, 3u, 0u, 3u, 0u));
    op = src(REG_CONSTANTS, 0u, 1u, 0u, 3u, 2u);
    op.Relative = 1;
    ADD2(program, OP_MOV, dst(REG_OUTPUT, 3u, 15u), op);
    op.Element = 17u;
    op.RelArray = 1;
    ADD3(program, OP_XOR, dst(REG_OUTPUT, 4u, 15u), op, src(REG_CONSTANTS, 0u, 0u, 1u, 2u, 3u));
    ADD2(program, OP_MOV, dst(REG_OUTPUT, 0u, 15u), imm(0u));
    ADD0(program, OP_RET);
    link_flow(program);
}

static int
run_program(const PROGRAM *program, const char *name, uint32_t seed, int expect_scratch)
{
    static GCN2_SEM_VM vm;
    PS4_GCN_PROGRAM shader = {0};
    uint32_t lane, output, ch, param;
    int result = -1;

    encode(program);
    if (Ps4GcnCompileDxbc(g_Tokens, g_TokenCount, NULL, 0u, NULL, 0u, NULL, 0u, 0u, &shader))
    {
        fprintf(stderr, "FAIL [%s, seed %u]: %s\n", name, seed, shader.ErrorMsg);
        return -1;
    }
    if ((shader.ScratchBytesPerWave != 0u) != ((shader.PgmRsrc2 & 1u) != 0u) ||
        (shader.ScratchBytesPerWave & 1023u) || (expect_scratch && !shader.ScratchBytesPerWave))
    {
        fprintf(stderr, "FAIL [%s, seed %u]: %u scratch bytes, PGM_RSRC2 0x%" PRIx32 "\n",
                name, seed, shader.ScratchBytesPerWave, shader.PgmRsrc2);
        goto done;
    }
    init_program_vm(&vm, &shader, UINT64_MAX);
    if (Gcn2SemMapMemory(&vm, GCN2_SEM_CODE_BASE, shader.Code, shader.CodeDwords * sizeof(uint32_t), 0))
        fatal("cannot map the code");
    for (lane = 0u; lane < LANES; ++lane)
        Gcn2SemSetLaneVgpr(&vm, 0u, lane, lane);
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "FAIL [%s, seed %u]: %s\n", name, seed, Gcn2SemError(&vm));
        goto done;
    }
    g_LongBranches += vm.InstructionCounts[1][0x20u]; /* s_setpc_b64 */
    for (lane = 0u; lane < LANES; ++lane)
    {
        model_run(program, lane);
        for (output = 1u; output <= OUTPUTS; ++output)
        {
            for (param = 0u; param < shader.ParamCount && shader.ParamRegMap[param] != output; ++param)
                ;
            for (ch = 0u; ch < 4u; ++ch)
                if (param == shader.ParamCount || vm.Exports[32u + param][lane][ch] != g_Model.Outputs[output][ch])
                {
                    fprintf(stderr, "FAIL [%s, seed %u]: o%u.%c of lane %u is 0x%08" PRIx32 ", not 0x%08" PRIx32 "\n",
                            name, seed, output, "xyzw"[ch], lane,
                            param == shader.ParamCount ? 0u : vm.Exports[32u + param][lane][ch],
                            g_Model.Outputs[output][ch]);
                    goto done;
                }
        }
    }
    result = 0;
done:
    Ps4GcnFreeProgram(&shader);
    return result;
}

/* A compute shader that keeps all its registers live. */
static void
encode_compute(uint32_t threads, uint32_t temps)
{
    uint32_t i, pass;

    g_TokenCount = 0u;
    push((5u << 16) | 0x50u); /* cs_5_0 */
    push(0u);
    push(0x9du | (3u << 24)); /* dcl_uav_raw u0 */
    push((0x1eu << 12) | (1u << 20));
    push(0u);
    push(0x68u | (2u << 24));
    push(temps);
    push(0x9bu | (4u << 24)); /* dcl_thread_group */
    push(threads);
    push(1u);
    push(1u);
    for (pass = 0u; pass < 2u; ++pass)
        for (i = 0u; i < temps; ++i)
        {
            const uint32_t start = g_TokenCount;
            const OPERAND d = dst(REG_TEMP, i, 15u), a = src(REG_TEMP, (i + 1u) % temps, 0u, 1u, 2u, 3u);
            const OPERAND value = imm(i);

            push(0u);
            encode_operand(&d, 1);
            encode_operand(pass ? &a : &value, 0);
            g_Tokens[start] = OP_MOV | ((g_TokenCount - start) << 24);
        }
    push(OP_RET | (1u << 24));
    g_Tokens[1] = g_TokenCount;
}

/* The waves of a group have to fit on one compute unit, or the dispatch never starts. */
static int
check_groups(void)
{
    static const uint32_t threads[] = {1u, 64u, 256u, 257u, 512u, 513u, 768u, 769u, 1024u};
    static const uint32_t temps[] = {2u, 12u, 20u, 40u, 70u, 200u};
    int failures = 0;
    uint32_t i, k;

    g_Spread = 1u;
    for (i = 0u; i < sizeof(threads) / sizeof(threads[0]); ++i)
        for (k = 0u; k < sizeof(temps) / sizeof(temps[0]); ++k)
        {
            const uint32_t waves = (threads[i] + 63u) / 64u;
            PS4_GCN_PROGRAM shader = {0};
            uint32_t vgprs;

            encode_compute(threads[i], temps[k]);
            if (Ps4GcnCompileDxbc(g_Tokens, g_TokenCount, NULL, 0u, NULL, 0u, NULL, 0u, 0u, &shader))
            {
                fprintf(stderr, "FAIL [%u threads, %u temps]: %s\n", threads[i], temps[k], shader.ErrorMsg);
                ++failures;
                continue;
            }
            vgprs = ((shader.PgmRsrc1 & 0x3fu) + 1u) * 4u;
            if ((waves + 3u) / 4u * vgprs > 256u)
            {
                fprintf(stderr, "FAIL [%u threads, %u temps]: %u waves with %u VGPRs on a compute unit\n",
                        threads[i], temps[k], waves, vgprs);
                ++failures;
            }
            Ps4GcnFreeProgram(&shader);
        }
    return failures;
}

int
main(void)
{
    static const SHAPE shapes[] = {
        {"small",                12u, 0u,   0u, 24u,  3u, 0, 1u, 0},
        {"small arrays",         12u, 3u,  24u, 24u,  3u, 0, 1u, 0},
        {"at the fixed limit",   48u, 0u,   0u, 40u,  3u, 0, 1u, 0},
        /* Beyond the fixed layout, and still within the VGPRs. */
        {"ten arrays",           12u, 10u, 40u, 24u,  3u, 0, 1u, 0},
        {"51 temps",             51u, 0u,   0u, 40u,  3u, 0, 1u, 0},
        {"sparse temps",         12u, 2u,  16u, 24u,  3u, 0, 372u, 0},
    };
    /* D3D allows 64 nested blocks. Each block also runs some statements of its own. */
    static const SHAPE deep_shapes[] = {
        {"15 nested blocks",     12u, 0u,   0u,  0u, 15u, 1, 1u, 0},
        {"64 nested blocks",     12u, 1u,  12u,  0u, 64u, 1, 1u, 0},
    };
    /* Beyond all VGPRs, up to the D3D limit of 4096 registers. */
    static const SHAPE scratch_shapes[] = {
        {"70 temps",             70u, 0u,   0u, 40u,  3u, 0, 1u, 0},
        {"200 temps and arrays", 200u, 3u, 90u, 40u,  3u, 0, 1u, 0},
        {"large array",          12u, 1u, 700u, 40u,  3u, 0, 1u, 0},
        {"64 blocks, 80 temps",  80u, 2u, 200u,  0u, 64u, 1, 1u, 0},
        {"1500 temps",          1500u, 0u,  0u, 40u,  2u, 0, 1u, 0},
        {"4096 registers",      2000u, 4u, 2096u, 60u, 2u, 0, 1u, 0},
    };
    /* Loops around more code than a branch instruction can cross. */
    static const SHAPE long_shape = {"long loops", 12u, 1u, 32u, 1400u, 0u, 0, 1u, 1};
    PROGRAM program = {0};
    uint32_t i, seed;
    int failures = 0;

    for (i = 0u; i < sizeof(shapes) / sizeof(shapes[0]); ++i)
        for (seed = 1u; seed <= 12u; ++seed)
        {
            g_Random = seed * 0x9e3779b9u;
            random_program(&program, &shapes[i]);
            failures += run_program(&program, shapes[i].Name, seed, 0) != 0;
        }
    for (i = 0u; i < sizeof(deep_shapes) / sizeof(deep_shapes[0]); ++i)
        for (seed = 1u; seed <= 60u; ++seed)
        {
            g_Random = seed * 0x9e3779b9u;
            random_program(&program, &deep_shapes[i]);
            failures += run_program(&program, deep_shapes[i].Name, seed, 0) != 0;
        }
    for (seed = 1u; seed <= 6u; ++seed)
    {
        g_Random = seed * 0x9e3779b9u;
        random_program(&program, &long_shape);
        failures += run_program(&program, long_shape.Name, seed, 0) != 0;
    }
    for (i = 0u; i < sizeof(scratch_shapes) / sizeof(scratch_shapes[0]); ++i)
        for (seed = 1u; seed <= (i < 4u ? 12u : 2u); ++seed)
        {
            g_Random = seed * 0x9e3779b9u;
            random_program(&program, &scratch_shapes[i]);
            failures += run_program(&program, scratch_shapes[i].Name, seed, 1) != 0;
        }
    for (i = 257u; i <= 4096u; i += 3839u)
    {
        index_program(&program, i);
        failures += run_program(&program, "nested indices", i, 0) != 0;
    }
    failures += check_groups();
    if (!g_LongBranches)
        fatal("no loop needed a long branch");
    for (i = 0u; i < MAX_ARRAYS; ++i)
        free(g_Model.Arrays[i]);
    free(program.Code);
    if (failures)
    {
        fprintf(stderr, "=== %d register limit failure(s) ===\n", failures);
        return 1;
    }
    puts("=== Register limit suite: every layout matched the CPU model ===");
    return 0;
}
