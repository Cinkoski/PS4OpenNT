/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     PS4 D3D11 semantic signature linkage
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "dxbc_gcn.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)
#define OSGN 0x4e47534fu
#define ISGN 0x4e475349u
#define ISG1 0x31475349u
#define DXBC 0x43425844u

static void write_dword(uint8_t *data, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        data[i] = (uint8_t)(value >> (8 * i));
}

static void entry(uint8_t *chunk, unsigned pos, unsigned name, unsigned index,
                  unsigned system, unsigned reg, unsigned mask, const char *text)
{
    write_dword(chunk + pos, name);
    write_dword(chunk + pos + 4, index);
    write_dword(chunk + pos + 8, system);
    write_dword(chunk + pos + 12, 3); /* D3D_REGISTER_COMPONENT_FLOAT32 */
    write_dword(chunk + pos + 16, reg);
    chunk[pos + 20] = mask;
    memcpy(chunk + name, text, strlen(text) + 1);
}

static int test_component_linkage(void)
{
    uint8_t vs[128] = {2, 0, 0, 0, 8}, ps[128] = {2, 0, 0, 0, 8};
    PS4_GCN_LINKAGE_SIGNATURE vs_sig, ps_sig;
    const PS4_GCN_COMPONENT_LINKAGE untouched = {0x33, {5, 6, 7, 8}, {1, 2, 3, 4}};
    PS4_GCN_COMPONENT_LINKAGE plan = untouched;

    /* TEXCOORD0 moves from o1.xy to v0.zw; COLOR0 moves the other way.
     * Both are packed into one export/input, so applying lanes in-place would clobber data. */
    entry(vs, 8, 64, 0, 0, 1, 3, "TEXCOORD");
    entry(vs, 32, 80, 0, 0, 1, 12, "COLOR");
    entry(ps, 8, 64, 0, 0, 0, 12, "texcoord");
    entry(ps, 32, 80, 0, 0, 0, 3, "COLOR");
    CHECK(!Ps4GcnReadLinkageSignature(vs, sizeof(vs), OSGN, PS4_GCN_STAGE_VS, &vs_sig));
    CHECK(!Ps4GcnReadLinkageSignature(ps, sizeof(ps), ISGN, PS4_GCN_STAGE_PS, &ps_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_REMAP);
    CHECK(plan.PsMask == 15 && !memcmp(plan.SourceRegister, "\1\1\1\1", 4) &&
          plan.SourceLane[0] == 2 && plan.SourceLane[1] == 3 &&
          plan.SourceLane[2] == 0 && plan.SourceLane[3] == 1);

    ps[28] = 3;
    ps[52] = 12;
    CHECK(!Ps4GcnReadLinkageSignature(ps, sizeof(ps), ISGN, PS4_GCN_STAGE_PS, &ps_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_DIRECT);
    CHECK(plan.PsMask == 15 && !memcmp(plan.SourceRegister, "\1\1\1\1", 4) &&
          plan.SourceLane[0] == 0 && plan.SourceLane[1] == 1 &&
          plan.SourceLane[2] == 2 && plan.SourceLane[3] == 3);

    write_dword(vs + 32 + 16, 2);
    CHECK(!Ps4GcnReadLinkageSignature(vs, sizeof(vs), OSGN, PS4_GCN_STAGE_VS, &vs_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_REMAP);
    CHECK(!memcmp(plan.SourceRegister, "\1\1\2\2", 4));
    plan = untouched;
    write_dword(vs + 32 + 16, 1);
    vs[32 + 20] = 4; /* Only one producer component for a two-component consumer. */
    CHECK(!Ps4GcnReadLinkageSignature(vs, sizeof(vs), OSGN, PS4_GCN_STAGE_VS, &vs_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_DEFAULT);
    CHECK(!memcmp(&plan, &untouched, sizeof(plan)));
    CHECK(Ps4GcnReadLinkageSignature(ps, 67, ISGN, PS4_GCN_STAGE_PS, &ps_sig) != 0);
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_LEGACY);
    CHECK(!memcmp(&plan, &untouched, sizeof(plan)));
    puts("PASS component linkage: DXBC xy/zw swap, direct lanes, merged exports, malformed legacy");
    return 0;
}

int main(void)
{
    uint8_t vs[128] = {3, 0, 0, 0, 8}, ps[128] = {2, 0, 0, 0, 8};
    uint8_t vs_container[176] = {0}, ps_container[176] = {0};
    PS4_GCN_LINKAGE_SIGNATURE vs_sig, ps_sig;
    PS4_GCN_COMPONENT_LINKAGE plan;

    entry(vs, 8, 80, 0, PS4_SV_POSITION, 0, 15, "SV_Position");
    entry(vs, 32, 92, 0, 0, 1, 15, "TEXCOORD");
    entry(vs, 56, 101, 1, 0, 2, 15, "TEXCOORD");
    entry(ps, 12, 72, 0, 0, 0, 15, "texcoord");
    entry(ps, 44, 81, 1, 0, 1, 15, "TEXCOORD");
    CHECK(!Ps4GcnReadLinkageSignature(vs, sizeof(vs), OSGN, PS4_GCN_STAGE_VS, &vs_sig));
    CHECK(!Ps4GcnReadLinkageSignature(ps, sizeof(ps), ISG1, PS4_GCN_STAGE_PS, &ps_sig));
    write_dword(vs_container, DXBC);
    write_dword(vs_container + 20, 1);
    write_dword(vs_container + 24, 44 + sizeof(vs));
    write_dword(vs_container + 28, 1);
    write_dword(vs_container + 32, 36);
    write_dword(vs_container + 36, OSGN);
    write_dword(vs_container + 40, sizeof(vs));
    memcpy(vs_container + 44, vs, sizeof(vs));
    write_dword(ps_container, DXBC);
    write_dword(ps_container + 20, 1);
    write_dword(ps_container + 24, 44 + sizeof(ps));
    write_dword(ps_container + 28, 1);
    write_dword(ps_container + 32, 36);
    write_dword(ps_container + 36, ISG1);
    write_dword(ps_container + 40, sizeof(ps));
    memcpy(ps_container + 44, ps, sizeof(ps));
    CHECK(!Ps4GcnReadDxbcLinkageSignature(
        vs_container, 44 + sizeof(vs), PS4_GCN_STAGE_VS, &vs_sig));
    CHECK(!Ps4GcnReadDxbcLinkageSignature(
        ps_container, 44 + sizeof(ps), PS4_GCN_STAGE_PS, &ps_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_DIRECT &&
          plan.SourceRegister[0] == 1);
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 1, &plan) == PS4_GCN_COMPONENT_LINKAGE_DIRECT &&
          plan.SourceRegister[0] == 2);

    entry(ps, 44, 81, 1, 0, 1, 3, "TEXCOORD");
    CHECK(!Ps4GcnReadLinkageSignature(ps, sizeof(ps), ISG1, PS4_GCN_STAGE_PS, &ps_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 1, &plan) == PS4_GCN_COMPONENT_LINKAGE_DIRECT &&
          plan.PsMask == 3 && plan.SourceRegister[0] == 2);
    entry(ps, 44, 81, 1, 0, 1, 12, "TEXCOORD");
    CHECK(!Ps4GcnReadLinkageSignature(ps, sizeof(ps), ISG1, PS4_GCN_STAGE_PS, &ps_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 1, &plan) == PS4_GCN_COMPONENT_LINKAGE_REMAP &&
          plan.PsMask == 12 && plan.SourceLane[2] == 0 && plan.SourceLane[3] == 1);
    entry(ps, 44, 81, 2, 0, 1, 15, "TEXCOORD");
    CHECK(!Ps4GcnReadLinkageSignature(ps, sizeof(ps), ISG1, PS4_GCN_STAGE_PS, &ps_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 1, &plan) == PS4_GCN_COMPONENT_LINKAGE_DEFAULT);
    entry(vs, 32, 92, 0, 0, 1, 3, "TEXCOORD");
    entry(ps, 12, 72, 0, 0, 0, 3, "TEXCOORD");
    entry(ps, 44, 81, 1, 0, 0, 12, "TEXCOORD");
    ps[0] = 1;
    CHECK(!Ps4GcnReadLinkageSignature(ps, sizeof(ps), ISG1, PS4_GCN_STAGE_PS, &ps_sig));
    CHECK(!Ps4GcnReadLinkageSignature(vs, sizeof(vs), OSGN, PS4_GCN_STAGE_VS, &vs_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_DIRECT &&
          plan.SourceRegister[0] == 1);
    ps[0] = 2;
    entry(vs, 56, 101, 1, 0, 2, 12, "TEXCOORD");
    CHECK(!Ps4GcnReadLinkageSignature(ps, sizeof(ps), ISG1, PS4_GCN_STAGE_PS, &ps_sig));
    CHECK(!Ps4GcnReadLinkageSignature(vs, sizeof(vs), OSGN, PS4_GCN_STAGE_VS, &vs_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_REMAP &&
          plan.SourceRegister[0] == 1 && plan.SourceRegister[2] == 2);
    entry(vs, 56, 101, 1, 0, 1, 12, "TEXCOORD");
    CHECK(!Ps4GcnReadLinkageSignature(vs, sizeof(vs), OSGN, PS4_GCN_STAGE_VS, &vs_sig));
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_DIRECT &&
          plan.PsMask == 15 && plan.SourceRegister[2] == 1);

    /* No valid metadata (including a name without a complete string) keeps legacy linkage. */
    CHECK(Ps4GcnReadLinkageSignature(ps, 75, ISG1, PS4_GCN_STAGE_PS, &ps_sig) != 0);
    CHECK(Ps4GcnPlanComponentLinkage(&vs_sig, &ps_sig, 0, &plan) == PS4_GCN_COMPONENT_LINKAGE_LEGACY);
    CHECK(Ps4GcnReadLinkageSignature(ps, sizeof(ps), ISGN, PS4_GCN_STAGE_VS, &vs_sig) != 0);
    write_dword(ps_container + 32, 180);
    CHECK(Ps4GcnReadDxbcLinkageSignature(
        ps_container, 44 + sizeof(ps), PS4_GCN_STAGE_PS, &ps_sig) != 0);
    puts("PASS PS4 semantic linkage: shifted registers, name/index, masks, and missing metadata");
    return test_component_linkage();
}
