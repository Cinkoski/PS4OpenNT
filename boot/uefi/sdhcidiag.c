/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * sdhcidiag.c - SD host (Wi-Fi) report, run once before the OS loader.
 *
 * PS4 (Baikal): the SDHCI function 0:20.3 (104D:90DA) carries the on-board
 * MediaTek MT7668 Wi-Fi/BT SDIO card, which LiberNT's sdbus.sys enumerates
 * (polled, PIO). The PS4 Linux loader switches BT/WLAN off before kexec and
 * PS4 Linux switches it back on through ICC (5:0 data 3 = on, 2 = off); so
 * does this, unless option "nowlan" is given. With "debug" the controller's
 * registers go to the UART (`sdhci:` lines): capabilities, version, present
 * state, power/clock/host control, interrupt status and enables. Read-only
 * apart from the ICC request: no reset, the bus master bit stays as
 * sb_dma_off() left it, memory decode is restored if it had to be enabled.
 */
#include "stub.h"
#include "ps4disp.h"
#include "ps4/disp/icc.h"

#define SB_DEV   0x14
#define SDHCI_FN 3
#define SDHCI_ID 0x90DA104D

static UINT32 rd(UINT64 phys) { return mmio_read32(g_uc_alias ? g_uc_alias + phys : phys); }

static void icc_wlan(void)
{
    UINT8 r[32], on = 3;
    int k;

    if (!icc.ok && !icc_init(g_map_limit, g_uc_alias)) {
        kputs("sdhci: ICC not available, BT/WLAN power state unknown\n");
        return;
    }
    memset(r, 0, sizeof(r));
    k = icc_cmd(5, 1, 0, 0, r, sizeof(r), 1000);
    if (k < 0 || !g_quiet_uart || g_debug)
        kprintf("sdhci: ICC BT/WLAN status (5:1): %d bytes: %02x %02x %02x %02x\n", k, r[0], r[1], r[2], r[3]);
    if (d_opt("nowlan", 0)) {
        BOOT_INFO("sdhci: nowlan: BT/WLAN power left as it is\n");
        return;
    }
    memset(r, 0, sizeof(r));
    k = icc_cmd(5, 0, &on, 1, r, sizeof(r), 1000);
    if (k < 0 || !g_quiet_uart || g_debug)
        kprintf("sdhci: ICC BT/WLAN on (5:0 {3}): %d (%02x %02x %02x %02x)\n", k, r[0], r[1], r[2], r[3]);
    udelay(100000);
    memset(r, 0, sizeof(r));
    k = icc_cmd(5, 1, 0, 0, r, sizeof(r), 1000);
    if (k < 0 || !g_quiet_uart || g_debug)
        kprintf("sdhci: ICC BT/WLAN status now: %d bytes: %02x %02x %02x %02x\n", k, r[0], r[1], r[2], r[3]);
}

static void caps_list(void)
{
    UINT32 p, v, n = 0;

    if (!(pci_cfg_read32(0, SB_DEV, SDHCI_FN, 4) & (1U << 20)))
        return;
    kputs("sdhci:   caps:");
    for (p = pci_cfg_read32(0, SB_DEV, SDHCI_FN, 0x34) & 0xFC; p >= 0x40 && n < 24; p = (v >> 8) & 0xFC, n++) {
        v = pci_cfg_read32(0, SB_DEV, SDHCI_FN, p);
        kprintf(" %02x@%02x=%08x", v & 0xFF, p, v);
    }
    kputs("\n");
}

static void regs(UINT64 b)
{
    UINT32 caps = rd(b + 0x40), caps2 = rd(b + 0x44), ver = rd(b + 0xFC) >> 16;
    UINT32 ps = rd(b + 0x24), hc = rd(b + 0x28), clk = rd(b + 0x2C), hc2 = rd(b + 0x3C);
    UINT32 base = (ver & 0xFF) >= 2 ? (caps >> 8) & 0xFF : (caps >> 8) & 0x3F;

    kprintf("sdhci:   version %04x (spec %u.00, vendor %02x) CAPS %08x CAPS2 %08x max current %08x\n", ver,
            (ver & 0xFF) + 1, ver >> 8, caps, caps2, rd(b + 0x48));
    kprintf("sdhci:   base clock %u MHz, timeout clock %u %cHz, max block %u, 8-bit %u, ADMA2 %u, HS %u, SDMA %u, "
            "3.3V %u 3.0V %u 1.8V %u, 64-bit %u, slot %s\n", base, caps & 0x3F, caps & 0x80 ? 'M' : 'k',
            512U << ((caps >> 16) & 3), (caps >> 18) & 1, (caps >> 19) & 1, (caps >> 21) & 1, (caps >> 22) & 1,
            (caps >> 24) & 1, (caps >> 25) & 1, (caps >> 26) & 1, (caps >> 28) & 1,
            (caps >> 30) == 0 ? "removable" : (caps >> 30) == 1 ? "embedded" : "shared");
    kprintf("sdhci:   SDR50 %u SDR104 %u DDR50 %u, clock multiplier %u\n", caps2 & 1, (caps2 >> 1) & 1,
            (caps2 >> 2) & 1, (caps2 >> 16) & 0xFF);
    kprintf("sdhci:   present state %08x: card inserted %u stable %u, CD pin %u, WP pin %u, DAT[3:0] %x, CMD %u\n",
            ps, (ps >> 16) & 1, (ps >> 17) & 1, (ps >> 18) & 1, (ps >> 19) & 1, (ps >> 20) & 0xF, (ps >> 24) & 1);
    kprintf("sdhci:   host ctrl %02x power %02x (bus power %u, %s) blockgap %02x wakeup %02x\n", hc & 0xFF,
            (hc >> 8) & 0xFF, (hc >> 8) & 1,
            ((hc >> 9) & 7) == 7 ? "3.3V" : ((hc >> 9) & 7) == 6 ? "3.0V" : ((hc >> 9) & 7) == 5 ? "1.8V" : "no V",
            (hc >> 16) & 0xFF, hc >> 24);
    kprintf("sdhci:   clock ctrl %04x (int clk on %u stable %u, SD clk on %u, divider %03x) timeout %02x reset %02x\n",
            clk & 0xFFFF, clk & 1, (clk >> 1) & 1, (clk >> 2) & 1, ((clk >> 8) & 0xFF) | ((clk >> 6) & 3) << 8,
            (clk >> 16) & 0xFF, clk >> 24);
    kprintf("sdhci:   int status %08x, status enable %08x, signal enable %08x, autocmd/host ctrl2 %08x\n",
            rd(b + 0x30), rd(b + 0x34), rd(b + 0x38), hc2);
}

void sdhci_diag(void)
{
    UINT32 cmd, lo;
    UINT64 base;

    if (!g_ps4_sb)
        return;
    if (pci_cfg_read32(0, SB_DEV, SDHCI_FN, 0) != SDHCI_ID) {
        kputs("sdhci: no Baikal SD host 104d:90da at 0:20.3\n");
        return;
    }
    icc_wlan();
    cmd = pci_cfg_read32(0, SB_DEV, SDHCI_FN, 4);
    lo = pci_cfg_read32(0, SB_DEV, SDHCI_FN, 0x10);
    base = lo & ~0xFULL;
    if (((lo >> 1) & 3) == 2)
        base |= (UINT64)pci_cfg_read32(0, SB_DEV, SDHCI_FN, 0x14) << 32;
    BOOT_INFO("sdhci: 0:20.3 104d:90da class %06x cmd %08x BAR0 %08x %08x int %08x\n",
            pci_cfg_read32(0, SB_DEV, SDHCI_FN, 8) >> 8, cmd, lo, pci_cfg_read32(0, SB_DEV, SDHCI_FN, 0x14),
            pci_cfg_read32(0, SB_DEV, SDHCI_FN, 0x3C));
    if (g_debug)
        caps_list();
    if ((lo & 1) || !base || base >= g_map_limit) {
        kprintf("sdhci: BAR0 0x%lx unusable\n", base);
        return;
    }
    if (!(cmd & 2))
        pci_cfg_write32(0, SB_DEV, SDHCI_FN, 4, (cmd & 0xFFFF) | 2);
    if (rd(base + 0x40) == 0xFFFFFFFF)
        kprintf("sdhci: at 0x%lx: not responding\n", base);
    else if (g_debug) {
        kprintf("sdhci: at 0x%lx:\n", base);
        regs(base);
    }
    if (!(cmd & 2))
        pci_cfg_write32(0, SB_DEV, SDHCI_FN, 4, cmd & 0xFFFF);
}
