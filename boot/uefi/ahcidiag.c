/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ahcidiag.c - PS4 Slim/Pro (Baikal) SATA AHCI PHY bring-up and report.
 *
 * On Baikal southbridge systems, the internal HDD AHCI controller lives in
 * BAR2/3 of PCI 0:20.7 (104D:90DE, shared with the two xHCI controllers),
 * while 0:20.2 (104D:90D9) BAR0 holds the secondary AHCI controller.
 *
 * Before handing off to the OS loader:
 *   - Log a read-only status line for 0:20.2 (104D:90D9) BAR0 with bus-master
 *     left disabled.
 *   - Report pre-init HBA and port 0 state on 0:20.7 BAR2.
 *   - Stop any running Orbis port 0 DMA engine cleanly (ST then FRE).
 *   - Unless "noahci" is on the cmdline, program the Baikal SATA PHY via the
 *     southbridge glue (0:20.4 104D:90DB BAR2 +0x180000 pulse/hold, BAR4
 *     +0xC000 EFUSE calibration) and vendor PHY registers at ABAR+0x2000..0x20DC.
 *     Default profile is "orbis" (trace 6..8, glue 108/44, EFUSE bit 18),
 *     matching the Baikal Slim internal HDD trace length 6; "ahcishared"
 *     selects the alternate shared profile (trace 3..5, glue 112/48, EFUSE
 *     bit 26), "ahciorbis" explicitly selects Orbis, and "ahcigen1" caps
 *     port 0 SCTL speed to Gen1 (1.5 Gbps).
 *   - Keep 0:20.7 memory decode and bus-master enabled (shared with xHCI).
 */
#include "stub.h"
#include "ps4disp.h"
#include "ps4/disp/dint.h"

#define SB_DEV      0x14
#define AHCI0_FN    2
#define GLUE_FN     4
#define XHCI_FN     7

#define AHCI0_ID    0x90D9104DU
#define GLUE_ID     0x90DB104DU
#define XHCI_ID     0x90DE104DU

#define GLUE_USB_OFF    0x180000ULL
#define GLUE_EFUSE_OFF  0x00C000ULL
#define EFUSE0_OFF      72U
#define EFUSE1_OFF      108U

#define AHCI_CAP        0x00U
#define AHCI_GHC        0x04U
#define AHCI_PI         0x0CU
#define AHCI_VS         0x10U
#define AHCI_VEND_B8    0xB8U
#define AHCI_PHY_READY  0xDCU
#define AHCI_P0_CMD     0x118U
#define AHCI_P0_TFD     0x120U
#define AHCI_P0_SIG     0x124U
#define AHCI_P0_SSTS    0x128U
#define AHCI_P0_SCTL    0x12CU

#define PCMD_ST         (1U << 0)
#define PCMD_FRE        (1U << 4)
#define PCMD_FR         (1U << 14)
#define PCMD_CR         (1U << 15)

static UINT64 va(UINT64 phys) { return g_uc_alias ? g_uc_alias + phys : phys; }
static UINT32 rd(UINT64 phys) { return mmio_read32(va(phys)); }
static void wr(UINT64 phys, UINT32 v) { mmio_write32(va(phys), v); }

static UINT64 read_bar64(UINT32 dev, UINT32 fn, UINT32 reg, int *is_io)
{
    UINT32 lo = pci_cfg_read32(0, dev, fn, reg);
    UINT64 base;

    if (is_io)
        *is_io = (lo & 1U) != 0;
    if (lo & 1U)
        return 0;
    base = lo & ~0xFULL;
    if (((lo >> 1) & 3U) == 2U)
        base |= (UINT64)pci_cfg_read32(0, dev, fn, reg + 4U) << 32;
    return base;
}

static int wait_clear(UINT64 phys, UINT32 mask, UINT64 timeout_us)
{
    UINT64 t0 = rdtsc();

    while (rd(phys) & mask) {
        if (rdtsc() - t0 > tsc_us(timeout_us))
            return 0;
    }
    return 1;
}

static void stop_port0_dma(UINT64 abar)
{
    UINT32 cmd = rd(abar + AHCI_P0_CMD);
    int st_ok = 1, fr_ok = 1;

    if (!(cmd & (PCMD_ST | PCMD_FRE)))
        return;
    if (cmd & PCMD_ST) {
        wr(abar + AHCI_P0_CMD, cmd & ~PCMD_ST);
        st_ok = wait_clear(abar + AHCI_P0_CMD, PCMD_CR, 500000);
    }
    cmd = rd(abar + AHCI_P0_CMD);
    if (cmd & PCMD_FRE) {
        wr(abar + AHCI_P0_CMD, cmd & ~PCMD_FRE);
        fr_ok = wait_clear(abar + AHCI_P0_CMD, PCMD_FR, 500000);
    }
    kprintf("ahci:   stopped p0 DMA (CMD %08x%s)\n", rd(abar + AHCI_P0_CMD),
            (st_ok && fr_ok) ? "" : " timeout");
}

static void log_state(const char *tag, UINT64 abar)
{
    UINT32 cap  = rd(abar + AHCI_CAP);
    UINT32 ghc  = rd(abar + AHCI_GHC);
    UINT32 pi   = rd(abar + AHCI_PI);
    UINT32 vs   = rd(abar + AHCI_VS);
    UINT32 pcmd = rd(abar + AHCI_P0_CMD);
    UINT32 ssts = rd(abar + AHCI_P0_SSTS);
    UINT32 tfd  = rd(abar + AHCI_P0_TFD);
    UINT32 sig  = rd(abar + AHCI_P0_SIG);

    kprintf("ahci:   %s CAP %08x GHC %08x PI %08x VS %08x\n", tag, cap, ghc, pi, vs);
    kprintf("ahci:   %s p0 CMD %08x SSTS %08x (det=%u spd=%u ipm=%u) TFD %08x SIG %08x\n",
            tag, pcmd, ssts, ssts & 0xFU, (ssts >> 4) & 0xFU, (ssts >> 8) & 0xFU, tfd, sig);
}

/* ---- Baikal SATA PHY bring-up ---- */

#define PHY_GLUE_DEV        0x14
#define PHY_GLUE_FN         4
#define PHY_GLUE_ID         0x90DB104DU
#define PHY_PCI_COMMAND     0x04
#define PHY_PCI_CMD_MEMORY  0x0002U
#define PHY_GLUE_BAR        0x18
#define PHY_FUSE_BAR        0x20
#define PHY_GLUE_OFFSET     0x180000U
#define PHY_FUSE_OFFSET     0xC000U
#define PHY_WINDOW_SIZE     0x100U
#define PHY_FUSE_TRIM       0x48
#define PHY_FUSE_VALID      0x6C
#define PHY_STATUS          0xDC    /* abar: bit 0 = PHY ready */
#define PHY_PORT0_SSTS      0x128   /* abar: port 0 link status */

struct phy_rmw {
    UINT32 off, keep, set;
};

struct phy_profile {
    UINT32 pulse, hold;         /* reset registers in the glue block */
    UINT32 valid_bit;           /* in PHY_FUSE_VALID */
    UINT32 trim_shift;          /* of the 16-bit field in PHY_FUSE_TRIM */
    struct phy_rmw rmw[19];
};

/* Index 0: profile S (trace 3 to 5), index 1: profile O (short internal trace 6). */
static const struct phy_profile phy_profiles[2] = {
    {
        0x70, 0x30, 26, 16,
        {
            { 0x204C, 0xFFC0FFFF, 0x001E0000 },
            { 0x204C, 0xC0FFFFFF, 0x00000000 },
            { 0x2054, 0xFFFF9FFF, 0x00002000 },
            { 0x207C, 0xFFFFF03F, 0x00000840 },
            { 0x207C, 0xFFFC0FFF, 0x00002000 },
            { 0x205C, 0xCFFFFFFF, 0x10000000 },
            { 0x2080, 0xFFFFF03F, 0x000008C0 },
            { 0x2080, 0xFFFC0FFF, 0x00007000 },
            { 0x205C, 0x3FFFFFFF, 0x40000000 },
            { 0x204C, 0xFFFFFFF0, 0x00000003 },
            { 0x206C, 0xFFFFF0FF, 0x00000100 },
            { 0x2084, 0xFFFFFF00, 0x00000043 },
            { 0x2040, 0xFFFFFFE0, 0x00000012 },
            { 0x2040, 0xFFFFC0FF, 0x00003100 },
            { 0x2040, 0xFFE0FFFF, 0x000E0000 },
            { 0x2040, 0xFFFFFF1F, 0x00000080 },
            { 0x201C, 0xFF0FFFFF, 0x00200000 },
            { 0x20DC, 0xFFFFE0FF, 0x00000400 },
            { 0x2024, 0xFFFFFFFF, 0x00000030 },
        },
    },
    {
        0x6C, 0x2C, 18, 0,
        {
            { 0x204C, 0xFFC0FFFF, 0x00200000 },
            { 0x204C, 0xC0FFFFFF, 0x01000000 },
            { 0x2054, 0xFFFF9FFF, 0x00002000 },
            { 0x207C, 0xFFFFF03F, 0x00000880 },
            { 0x207C, 0xFFFC0FFF, 0x00006000 },
            { 0x205C, 0xCFFFFFFF, 0x10000000 },
            { 0x2080, 0xFFFFF03F, 0x00000900 },
            { 0x2080, 0xFFFC0FFF, 0x0000F000 },
            { 0x205C, 0x3FFFFFFF, 0x40000000 },
            { 0x204C, 0xFFFFFFF0, 0x00000005 },
            { 0x206C, 0xFFFFF0FF, 0x00000200 },
            { 0x2084, 0xFFFFFF00, 0x00000055 },
            { 0x2040, 0xFFFFFFE0, 0x00000012 },
            { 0x2040, 0xFFFFC0FF, 0x00003100 },
            { 0x2040, 0xFFE0FFFF, 0x000E0000 },
            { 0x2040, 0xFFFFFF1F, 0x00000080 },
            { 0x201C, 0xFF0FFFFF, 0x00200000 },
            { 0x20DC, 0xFFFFE0FF, 0x00000400 },
            { 0x2024, 0xFFFFFFFF, 0x00000030 },
        },
    },
};

static UINT32 phy_read(UINT64 phys)
{
    return mmio_read32(phys + g_uc_alias);
}

static void phy_write(UINT64 phys, UINT32 v)
{
    mmio_write32(phys + g_uc_alias, v);
}

static void phy_update(UINT64 phys, UINT32 keep, UINT32 set)
{
    phy_write(phys, (phy_read(phys) & keep) | set);
}

/* Physical address of a window in a 64-bit memory BAR of the glue function,
 * 0 if the BAR is unusable or the window is not mapped. */
static UINT64 phy_window(UINT32 bar_reg, UINT32 offset)
{
    UINT32 lo = pci_cfg_read32(0, PHY_GLUE_DEV, PHY_GLUE_FN, bar_reg);
    UINT32 hi = pci_cfg_read32(0, PHY_GLUE_DEV, PHY_GLUE_FN, bar_reg + 4);
    UINT64 base = ((UINT64)hi << 32) | (lo & ~0xFU);

    if ((lo & 1) || !base)
        return 0;
    if (base > g_map_limit || g_map_limit - base < (UINT64)offset + PHY_WINDOW_SIZE)
        return 0;
    return base + offset;
}

/* abar: physical base of the internal-disk AHCI block, port 0 stopped.
 * use_orbis: 1 = profile O, 0 = profile S. */
static void ahci_phy_bringup(UINT64 abar, int use_orbis)
{
    const struct phy_profile *p = &phy_profiles[use_orbis ? 1 : 0];
    UINT32 t0 = 40, t1 = 16, t2 = 16;
    UINT64 glue, fuse;
    UINT32 cmd, trim, status;
    UINTN i;

    if (pci_cfg_read32(0, PHY_GLUE_DEV, PHY_GLUE_FN, 0) != PHY_GLUE_ID)
        return;
    glue = phy_window(PHY_GLUE_BAR, PHY_GLUE_OFFSET);
    fuse = phy_window(PHY_FUSE_BAR, PHY_FUSE_OFFSET);
    if (!glue || !fuse)
        return;

    /* Upper half as 0: its status bits are write-one-to-clear. */
    cmd = pci_cfg_read32(0, PHY_GLUE_DEV, PHY_GLUE_FN, PHY_PCI_COMMAND) & 0xFFFF;
    if (!(cmd & PHY_PCI_CMD_MEMORY))
        pci_cfg_write32(0, PHY_GLUE_DEV, PHY_GLUE_FN, PHY_PCI_COMMAND, cmd | PHY_PCI_CMD_MEMORY);

    /* Reset, and hold the PHY while it is programmed. */
    phy_write(glue + p->pulse, 1);
    phy_write(glue + p->hold, 1);
    phy_write(glue + p->pulse, 0);

    /* Factory trim */
    if (phy_read(fuse + PHY_FUSE_VALID) & (1U << p->valid_bit)) {
        trim = phy_read(fuse + PHY_FUSE_TRIM) >> p->trim_shift;
        t0 = trim & 0x3F;
        t1 = (trim >> 6) & 0x1F;
        t2 = (trim >> 11) & 0x1F;
    }
    phy_update(abar + 0x20A0, 0xFBFF03FF, (t0 << 10) | 0x04000000);
    phy_update(abar + 0x2014, 0xFFFFFFFF, 0x00100000);
    phy_update(abar + 0x2054, 0xFFFFF07F, t1 << 7);
    phy_update(abar + 0x201C, 0xFFFFFFFF, 0x00000004);
    phy_update(abar + 0x2078, 0xFFFFFE0F, t2 << 4);

    for (i = 0; i < ARRAY_SIZE(p->rmw); i++)
        phy_update(abar + p->rmw[i].off, p->rmw[i].keep, p->rmw[i].set);

    phy_write(glue + p->hold, 0);
    for (i = 0; i < 100; i++) {
        status = phy_read(abar + PHY_STATUS);
        if (status & 1)
            break;
        udelay(10);
    }
    if (status & 1)
        BOOT_INFO("ahci: PHY ready, status %08x after %u us\n", status, (UINT32)i * 10);
    else
        kprintf("ahci: PHY NOT ready, status %08x after %u us\n", status, (UINT32)i * 10);

    /* AHCI identity: capabilities, one implemented port, port 0 command */
    phy_update(abar + 0x00, 0xE7FFFFFF, 0);
    phy_write(abar + 0x0C, 1);
    phy_update(abar + 0xB8, 0xFFFDFFFF, 0);
    phy_update(abar + 0x118, 0xFFE3FFFF, 0x00040000);
    if (d_opt("ahcigen1", 0))
        phy_update(abar + 0x12C, 0xFFFFFF0F, 0x00000010);   /* 1.5 Gbit/s only */

    if (!(cmd & PHY_PCI_CMD_MEMORY))
        pci_cfg_write32(0, PHY_GLUE_DEV, PHY_GLUE_FN, PHY_PCI_COMMAND, cmd);

    for (i = 0; i < 200 && (phy_read(abar + PHY_PORT0_SSTS) & 0xF) != 3; i++)
        udelay(1000);
}

static void report_ahci0_readonly(void)
{
    UINT32 id, cmd;
    UINT64 bar0;
    int is_io = 0;

    id = pci_cfg_read32(0, SB_DEV, AHCI0_FN, 0);
    if (id != AHCI0_ID)
        return;

    cmd = pci_cfg_read32(0, SB_DEV, AHCI0_FN, 4);
    bar0 = read_bar64(SB_DEV, AHCI0_FN, 0x10, &is_io);
    if (is_io || !bar0 || bar0 + 0x200ULL > g_map_limit) {
        kprintf("ahci: 0:20.2 104d:90d9 cmd %04x BAR0 0x%lx unusable (BM %s)\n",
                cmd & 0xFFFFU, bar0, (cmd & 4U) ? "on" : "off");
        return;
    }

    /* Enable only memory decode transiently; never touch bus-master bit. */
    if (!(cmd & 2U))
        pci_cfg_write32(0, SB_DEV, AHCI0_FN, 4, (cmd & 0xFFFFU) | 2U);

    UINT32 cap  = rd(bar0 + AHCI_CAP);
    UINT32 ghc  = rd(bar0 + AHCI_GHC);
    UINT32 pi   = rd(bar0 + AHCI_PI);
    UINT32 vs   = rd(bar0 + AHCI_VS);
    UINT32 ssts = rd(bar0 + AHCI_P0_SSTS);
    UINT32 sig  = rd(bar0 + AHCI_P0_SIG);

    if (!(cmd & 2U))
        pci_cfg_write32(0, SB_DEV, AHCI0_FN, 4, cmd & 0xFFFFU);

    kprintf("ahci: 0:20.2 104d:90d9 BAR0 0x%lx CAP %08x GHC %08x PI %08x VS %08x p0 SSTS %08x SIG %08x (BM %s)\n",
            bar0, cap, ghc, pi, vs, ssts, sig, (cmd & 4U) ? "on" : "off");
}

void ahci_diag(void)
{
    UINT32 cmd;
    UINT64 abar;
    int is_io = 0, use_orbis = 1;

    if (!g_ps4_sb)
        return;

    if (!g_quiet_uart || g_debug)
        report_ahci0_readonly();

    if (pci_cfg_read32(0, SB_DEV, XHCI_FN, 0) != XHCI_ID) {
        kputs("ahci: no 104d:90de at 0:20.7\n");
        return;
    }

    cmd = pci_cfg_read32(0, SB_DEV, XHCI_FN, 4);
    abar = read_bar64(SB_DEV, XHCI_FN, 0x18, &is_io);
    if (is_io || !abar || abar + 0x2200ULL > g_map_limit) {
        kprintf("ahci: 0:20.7 104d:90de BAR2 0x%lx unusable (cmd %04x)\n", abar, cmd & 0xFFFFU);
        return;
    }

    /* Ensure 0:20.7 memory decode + bus-master are enabled (shared with xHCI). */
    if ((cmd & 6U) != 6U) {
        pci_cfg_write32(0, SB_DEV, XHCI_FN, 4, (cmd & 0xFFFFU) | 6U);
        cmd = pci_cfg_read32(0, SB_DEV, XHCI_FN, 4);
    }

    BOOT_INFO("ahci: 0:20.7 104d:90de BAR2 0x%lx cmd %04x (sata1, internal HDD)\n", abar, cmd & 0xFFFFU);
    if (rd(abar + AHCI_CAP) == 0xFFFFFFFFU && rd(abar + AHCI_VS) == 0xFFFFFFFFU) {
        kputs("ahci:   BAR2 not responding\n");
        return;
    }

    if (g_debug)
        log_state("pre ", abar);

    if (d_opt("noahci", 0)) {
        kputs("ahci:   noahci: PHY init skipped\n");
        return;
    }

    stop_port0_dma(abar);

    if (d_opt("ahcishared", 0))
        use_orbis = 0;
    if (d_opt("ahciorbis", 0))
        use_orbis = 1;

    ahci_phy_bringup(abar, use_orbis);

    /* Verify MEM+BM remain enabled after PHY init. */
    cmd = pci_cfg_read32(0, SB_DEV, XHCI_FN, 4);
    if ((cmd & 6U) != 6U)
        pci_cfg_write32(0, SB_DEV, XHCI_FN, 4, (cmd & 0xFFFFU) | 6U);

    if (g_debug)
        log_state("post", abar);
}
