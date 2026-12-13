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

typedef struct {
    UINT32 reg;
    UINT32 mask;
    UINT32 val;
} phy_rmw_t;

static UINT64 va(UINT64 phys) { return g_uc_alias ? g_uc_alias + phys : phys; }
static UINT32 rd(UINT64 phys) { return mmio_read32(va(phys)); }
static void wr(UINT64 phys, UINT32 v) { mmio_write32(va(phys), v); }

static void rmw(UINT64 phys, UINT32 mask, UINT32 val)
{
    wr(phys, (rd(phys) & mask) | val);
}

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

static const phy_rmw_t k_phy_orbis[] = {
    { 0x204CU, 0xFFC0FFFFU, 0x00200000U },
    { 0x204CU, 0xC0FFFFFFU, 0x01000000U },
    { 0x2054U, 0xFFFF9FFFU, 0x00002000U },
    { 0x207CU, 0xFFFFF03FU, 0x00000880U },
    { 0x207CU, 0xFFFC0FFFU, 0x00006000U },
    { 0x205CU, 0xCFFFFFFFU, 0x10000000U },
    { 0x2080U, 0xFFFFF03FU, 0x00000900U },
    { 0x2080U, 0xFFFC0FFFU, 0x0000F000U },
    { 0x205CU, 0x3FFFFFFFU, 0x40000000U },
    { 0x204CU, 0xFFFFFFF0U, 0x00000005U },
    { 0x206CU, 0xFFFFF0FFU, 0x00000200U },
    { 0x2084U, 0xFFFFFF00U, 0x00000055U },
};

static const phy_rmw_t k_phy_shared[] = {
    { 0x204CU, 0xFFC0FFFFU, 0x001E0000U },
    { 0x204CU, 0xC0FFFFFFU, 0x00000000U },
    { 0x2054U, 0xFFFF9FFFU, 0x00002000U },
    { 0x207CU, 0xFFFFF03FU, 0x00000840U },
    { 0x207CU, 0xFFFC0FFFU, 0x00002000U },
    { 0x205CU, 0xCFFFFFFFU, 0x10000000U },
    { 0x2080U, 0xFFFFF03FU, 0x000008C0U },
    { 0x2080U, 0xFFFC0FFFU, 0x00007000U },
    { 0x205CU, 0x3FFFFFFFU, 0x40000000U },
    { 0x204CU, 0xFFFFFFF0U, 0x00000003U },
    { 0x206CU, 0xFFFFF0FFU, 0x00000100U },
    { 0x2084U, 0xFFFFFF00U, 0x00000043U },
};

static const phy_rmw_t k_phy_tail[] = {
    { 0x2040U, 0xFFFFFFE0U, 0x00000012U },
    { 0x2040U, 0xFFFFC0FFU, 0x00003100U },
    { 0x2040U, 0xFFE0FFFFU, 0x000E0000U },
    { 0x2040U, 0xFFFFFF1FU, 0x00000080U },
    { 0x201CU, 0xFF0FFFFFU, 0x00200000U },
    { 0x20DCU, 0xFFFFE0FFU, 0x00000400U },
    { 0x2024U, 0xFFFFFFFFU, 0x00000030U },
};

static void phy_init_sata1(UINT64 abar, int use_orbis)
{
    UINT32 gcmd, efuse0, efuse1, tune0 = 40, tune1 = 16, tune2 = 16;
    UINT32 pulse_off, hold_off, i;
    UINT64 bar2, bar4;
    int io2 = 0, io4 = 0, efuse_hit = 0, ready = 0;
    const phy_rmw_t *prof;
    UINTN prof_len;

    if (pci_cfg_read32(0, SB_DEV, GLUE_FN, 0) != GLUE_ID) {
        kputs("ahci: glue 0:20.4 104d:90db not found, skipping PHY init\n");
        return;
    }

    bar2 = read_bar64(SB_DEV, GLUE_FN, 0x18, &io2);
    bar4 = read_bar64(SB_DEV, GLUE_FN, 0x20, &io4);
    if (io2 || io4 || !bar2 || !bar4 ||
        bar2 + GLUE_USB_OFF + 0x100ULL > g_map_limit ||
        bar4 + GLUE_EFUSE_OFF + 0x100ULL > g_map_limit) {
        kprintf("ahci: glue BAR2 0x%lx BAR4 0x%lx unusable\n", bar2, bar4);
        return;
    }

    gcmd = pci_cfg_read32(0, SB_DEV, GLUE_FN, 4);
    if (!(gcmd & 2U))
        pci_cfg_write32(0, SB_DEV, GLUE_FN, 4, (gcmd & 0xFFFFU) | 2U);

    if (use_orbis) {
        pulse_off = 108U;
        hold_off  = 44U;
        prof      = k_phy_orbis;
        prof_len  = sizeof(k_phy_orbis) / sizeof(k_phy_orbis[0]);
    } else {
        pulse_off = 112U;
        hold_off  = 48U;
        prof      = k_phy_shared;
        prof_len  = sizeof(k_phy_shared) / sizeof(k_phy_shared[0]);
    }

    /* Assert PHY reset pulse and hold via southbridge glue. */
    wr(bar2 + GLUE_USB_OFF + pulse_off, 1U);
    wr(bar2 + GLUE_USB_OFF + hold_off,  1U);
    wr(bar2 + GLUE_USB_OFF + pulse_off, 0U);

    /* Read per-chip EFUSE tuning values (default 40/16/16 if valid bit clear). */
    efuse0 = rd(bar4 + GLUE_EFUSE_OFF + EFUSE0_OFF);
    efuse1 = rd(bar4 + GLUE_EFUSE_OFF + EFUSE1_OFF);
    if (use_orbis) {
        if (efuse1 & (1U << 18)) {
            efuse_hit = 1;
            tune0 = efuse0 & 0x3FU;
            tune1 = (efuse0 >> 6) & 0x1FU;
            tune2 = (efuse0 >> 11) & 0x1FU;
        }
    } else {
        if (efuse1 & (1U << 26)) {
            efuse_hit = 1;
            tune0 = (efuse0 >> 16) & 0x3FU;
            tune1 = (efuse0 >> 22) & 0x1FU;
            tune2 = (efuse0 >> 27) & 0x1FU;
        }
    }

    DBG("ahci:   PHY profile=%s (trace %s, glue %u/%u) EFUSE %08x/%08x (%s) tune=%u:%u:%u\n",
            use_orbis ? "orbis" : "shared",
            use_orbis ? "6" : "3-5",
            pulse_off, hold_off, efuse0, efuse1,
            efuse_hit ? "efuse" : "default", tune0, tune1, tune2);

    /* Apply EFUSE tuning and profile-specific PHY parameters. */
    rmw(abar + 0x20A0U, 0xFBFF03FFU, (tune0 << 10) | 0x04000000U);
    rmw(abar + 0x2014U, 0xFFFFFFFFU, 0x00100000U);
    rmw(abar + 0x2054U, 0xFFFFF07FU, tune1 << 7);
    rmw(abar + 0x201CU, 0xFFFFFFFFU, 0x00000004U);
    rmw(abar + 0x2078U, 0xFFFFFE0FU, tune2 << 4);

    for (i = 0; i < prof_len; i++)
        rmw(abar + prof[i].reg, prof[i].mask, prof[i].val);
    for (i = 0; i < sizeof(k_phy_tail) / sizeof(k_phy_tail[0]); i++)
        rmw(abar + k_phy_tail[i].reg, k_phy_tail[i].mask, k_phy_tail[i].val);

    /* Release PHY hold and poll for PHY ready (ABAR+0xDC bit 0). */
    wr(bar2 + GLUE_USB_OFF + hold_off, 0U);
    for (i = 0; i < 100U; i++) {
        if (rd(abar + AHCI_PHY_READY) & 1U) {
            ready = 1;
            break;
        }
        udelay(10);
    }

    /* Finalize Baikal AHCI capability, implemented port mask, and port 0 mode. */
    rmw(abar + AHCI_CAP, 0xE7FFFFFFU, 0U);
    wr(abar + AHCI_PI, 1U);
    rmw(abar + AHCI_VEND_B8, 0xFFFDFFFFU, 0U);
    rmw(abar + AHCI_P0_CMD, 0xFFE3FFFFU, 0x00040000U);
    if (d_opt("ahcigen1", 0))
        rmw(abar + AHCI_P0_SCTL, ~0xF0U, 0x10U);

    if (!ready || !g_quiet_uart || g_debug)
        kprintf("ahci:   PHY ready=%u (0xDC=%08x, %u us)%s\n", ready, rd(abar + AHCI_PHY_READY),
                i * 10U, d_opt("ahcigen1", 0) ? " gen1-cap" : "");

    if (!(gcmd & 2U))
        pci_cfg_write32(0, SB_DEV, GLUE_FN, 4, gcmd & 0xFFFFU);

    /* Brief read-only wait for OOB link establishment (up to 200 ms). */
    for (i = 0; i < 200U; i++) {
        if ((rd(abar + AHCI_P0_SSTS) & 0xFU) == 3U)
            break;
        udelay(1000);
    }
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

    phy_init_sata1(abar, use_orbis);

    /* Verify MEM+BM remain enabled after PHY init. */
    cmd = pci_cfg_read32(0, SB_DEV, XHCI_FN, 4);
    if ((cmd & 6U) != 6U)
        pci_cfg_write32(0, SB_DEV, XHCI_FN, 4, (cmd & 0xFFFFU) | 6U);

    if (g_debug)
        log_state("post", abar);
}
