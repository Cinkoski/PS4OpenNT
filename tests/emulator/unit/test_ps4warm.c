/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: ps4.c -ffunction-sections -Wl,--gc-sections
#include "shim.h"

#define AHCI_BAR 0x1000

UINT64 g_map_limit = 1UL << 32;
UINT64 g_uc_alias;
UINT64 disp_va, disp_map_limit;

static UINT32 ahci[0x1100 / 4];
static UINT32 endpoint_cmd;
static UINT32 host_writes, gpu_checks;
static int endpoint_stuck, gpu_busy;

UINT32 pci_cfg_read32(UINT32 bus, UINT32 dev, UINT32 fn, UINT32 reg)
{
    if (bus == 0 && dev == 0 && fn == 0) {
        if (reg == 0) return 0x14361022;
        if (reg == 4) return 4;
        if (reg == 8) return 0x06000000;
    }
    if (bus == 0 && dev == 1 && fn == 0) {
        if (reg == 0) return 0x99231002;
        if (reg == 4) return endpoint_cmd;
        if (reg == 8) return 0x03000000;
    }
    if (bus == 0 && dev == 20 && fn == 7) {
        if (reg == 0) return 0x90de104d;
        if (reg == 4) return 2;
        if (reg == 8) return 0x08800700;
        if (reg == 0x18) return AHCI_BAR;
    }
    return ~0U;
}

void pci_cfg_write32(UINT32 bus, UINT32 dev, UINT32 fn, UINT32 reg, UINT32 val)
{
    if (bus == 0 && dev == 0 && fn == 0 && reg == 4)
        host_writes++;
    if (bus == 0 && dev == 1 && fn == 0 && reg == 4 && !endpoint_stuck)
        endpoint_cmd = val;
}

int gpu_warm_quiesce(void)
{
    gpu_checks++;
    return !gpu_busy;
}

int main(void)
{
    g_ps4_sb = 0x90db104d;
    g_uc_alias = (UINT64)(UINTN)ahci - AHCI_BAR;
    ahci[0] = 0x6526ff80;
    ahci[3] = 1;
    ahci[0x118 / 4] = 0x11;
    endpoint_cmd = 6;
    CHECK(ps4_warm_quiesce());
    CHECK_EQ(host_writes, 0);
    CHECK_EQ(endpoint_cmd, 2);
    CHECK_EQ(ahci[0x118 / 4], 0);
    CHECK_EQ(gpu_checks, 1);

    endpoint_stuck = 1;
    endpoint_cmd = 6;
    CHECK(!ps4_warm_quiesce());
    CHECK_EQ(host_writes, 0);
    CHECK_EQ(gpu_checks, 1);

    endpoint_stuck = 0;
    gpu_busy = 1;
    CHECK(!ps4_warm_quiesce());
    CHECK_EQ(endpoint_cmd, 2);
    CHECK_EQ(gpu_checks, 2);
    return unit_report();
}
