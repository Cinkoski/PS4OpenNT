/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * gbediag.c - Read-only Baikal Gigabit Ethernet report, run once before the OS loader.
 *
 * PS4 (Baikal): 0:20.1 (104D:90D8) is the on-board Gigabit Ethernet MAC, paired
 * with the southbridge glue function 0:20.4 (104D:90DB). sb_dma_off() already
 * cleared Bus Master on 0:20.1 so Orbis-left DMA cannot corrupt the framebuffer;
 * this report is strictly read-only on MMIO and never enables Bus Master
 * (memory decode is restored if it had to be temporarily enabled).
 */
#include "stub.h"

#define SB_DEV      0x14
#define GBE_FN      1
#define GLUE_FN     4
#define GBE_ID      0x90D8104D
#define GLUE_ID     0x90DB104D
#define GLUE_GATE   0x110450ULL

static UINT32 rd(UINT64 phys) { return mmio_read32(g_uc_alias ? g_uc_alias + phys : phys); }

static UINT64 pci_bar_mmio(UINT32 dev, UINT32 fn, UINT32 off, UINT32 *lo_out, UINT32 *hi_out)
{
    UINT32 lo = pci_cfg_read32(0, dev, fn, off);
    UINT32 hi = 0;
    UINT64 base;

    if (lo_out) *lo_out = lo;
    if (lo & 1) {
        if (hi_out) *hi_out = 0;
        return 0;
    }
    base = lo & ~0xFULL;
    if (((lo >> 1) & 3) == 2) {
        hi = pci_cfg_read32(0, dev, fn, off + 4);
        base |= (UINT64)hi << 32;
    }
    if (hi_out) *hi_out = hi;
    return base;
}

static void dump_glue_gate(void)
{
    UINT32 id = pci_cfg_read32(0, SB_DEV, GLUE_FN, 0);
    UINT32 cmd, lo, hi, gate;
    UINT64 bar2;

    if (id != GLUE_ID) {
        kprintf("gbe: glue 0:20.4 id %08x (expected %08x)\n", id, GLUE_ID);
        return;
    }
    cmd = pci_cfg_read32(0, SB_DEV, GLUE_FN, 4);
    bar2 = pci_bar_mmio(SB_DEV, GLUE_FN, 0x18, &lo, &hi);
    if (!bar2 || bar2 > g_map_limit || GLUE_GATE + 4 > g_map_limit - bar2) {
        kprintf("gbe: glue 0:20.4 cmd %08x BAR2 %08x %08x unusable\n", cmd, lo, hi);
        return;
    }
    if (!(cmd & 2))
        pci_cfg_write32(0, SB_DEV, GLUE_FN, 4, (cmd & 0xFFFF) | 2);
    gate = rd(bar2 + GLUE_GATE);
    if (!(cmd & 2))
        pci_cfg_write32(0, SB_DEV, GLUE_FN, 4, cmd & 0xFFFF);
    DBG("gbe: glue 0:20.4 104d:90db cmd %08x BAR2 0x%lx gate[0x110450]=%08x\n",
            cmd, bar2, gate);
}

void gbe_diag(void)
{
    UINT32 cmd, lo, hi;
    UINT64 base;

    if (!g_ps4_sb)
        return;
    if (pci_cfg_read32(0, SB_DEV, GBE_FN, 0) != GBE_ID) {
        kputs("gbe: no Baikal GbE 104d:90d8 at 0:20.1\n");
        return;
    }

    cmd = pci_cfg_read32(0, SB_DEV, GBE_FN, 4);
    base = pci_bar_mmio(SB_DEV, GBE_FN, 0x10, &lo, &hi);
    BOOT_INFO("gbe: 0:20.1 104d:90d8 class %06x cmd %08x BAR0 %08x %08x int %08x\n",
            pci_cfg_read32(0, SB_DEV, GBE_FN, 8) >> 8, cmd, lo, hi,
            pci_cfg_read32(0, SB_DEV, GBE_FN, 0x3C));

    if (!base || base > g_map_limit || 0x58 > g_map_limit - base) {
        kprintf("gbe: BAR0 0x%lx unusable\n", base);
    } else {
        UINT32 st, cfg, arl, mac14, mac18, txc, rxc, txd, rxd, txb, rxb, is, im;

        if (!(cmd & 2))
            pci_cfg_write32(0, SB_DEV, GBE_FN, 4, (cmd & 0xFFFF) | 2);
        st = rd(base + 0x04);
        cfg = rd(base + 0x08);
        arl = rd(base + 0x10);
        mac14 = rd(base + 0x14);
        mac18 = rd(base + 0x18);
        txc = rd(base + 0x34);
        rxc = rd(base + 0x38);
        txd = rd(base + 0x3C);
        rxd = rd(base + 0x40);
        txb = rd(base + 0x44);
        rxb = rd(base + 0x48);
        is = rd(base + 0x50);
        im = rd(base + 0x54);
        if (!(cmd & 2))
            pci_cfg_write32(0, SB_DEV, GBE_FN, 4, cmd & 0xFFFF);

        if (st == 0xFFFFFFFF && cfg == 0xFFFFFFFF) {
            kprintf("gbe: at 0x%lx: not responding\n", base);
        } else {
            DBG("gbe:   MAC %02x:%02x:%02x:%02x:%02x:%02x (14=%08x 18=%08x) stat=%08x cfg=%08x arl=%08x\n",
                    (mac14 >> 8) & 0xFF, mac14 & 0xFF,
                    (mac18 >> 24) & 0xFF, (mac18 >> 16) & 0xFF, (mac18 >> 8) & 0xFF, mac18 & 0xFF,
                    mac14, mac18, st, cfg, arl);
            DBG("gbe:   TX ctrl=%08x dptr=%08x base=%08x | RX ctrl=%08x dptr=%08x base=%08x\n",
                    txc, txd, txb, rxc, rxd, rxb);
            DBG("gbe:   INT stat=%08x mask=%08x\n", is, im);
        }
    }

    dump_glue_gate();
}
