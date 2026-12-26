/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pcichk.c - PCI (CF8/CFC and ECAM) and GPU register checks, see checks.h */
#include "checks.h"

#define mmMC_VM_FB_LOCATION   0x809
#define mmMC_VM_AGP_TOP       0x80a
#define mmMC_VM_AGP_BOT       0x80b
#define mmMC_VM_AGP_BASE      0x80c
#define mmMC_VM_FB_OFFSET     0x81a
#define mmCRTC_CONTROL        0x1b9c
#define mmCRTC_FRAME_COUNT    0x1ba6
#define mmGRPH_ENABLE         0x1a00
#define mmGRPH_CONTROL        0x1a01
#define mmGRPH_SURFACE_LO     0x1a04
#define mmGRPH_X_END          0x1a0d
#define mmGRPH_Y_END          0x1a0e

static const u32 crtc_off[6] = { 0, 0x300, 0x2600, 0x2900, 0x2c00, 0x2f00 };

u64 chk_gpu_bar;

u32 chk_cfg_rd(int ecam, u32 b, u32 d, u32 f, u32 r)
{
    if (ecam)
        return *(volatile u32 *)(disp_va + PS4_ECAM + ((u64)b << 20 | d << 15 | f << 12 | (r & 0xFFC)));
    return d_pci_rd(b, d, f, r);
}

void chk_cfg_wr(int ecam, u32 b, u32 d, u32 f, u32 r, u32 v)
{
    if (ecam)
        *(volatile u32 *)(disp_va + PS4_ECAM + ((u64)b << 20 | d << 15 | f << 12 | (r & 0xFFC))) = v;
    else
        d_pci_wr(b, d, f, r, v);
}

static int present(u32 id)
{
    return id != 0xFFFFFFFF && id != 0 && (id & 0xFFFF) != 0xFFFF;
}

int chk_pci_scan(u32 bus, int ecam)
{
    int n = 0, alias = 0;

    for (u32 d = 0; d < 32; d++)
        for (u32 f = 0; f < 8; f++) {
            u32 id = chk_cfg_rd(ecam, bus, d, f, 0), cls, hdr;
            if (!present(id)) {
                if (!f)
                    break;
                continue;
            }
            cls = chk_cfg_rd(ecam, bus, d, f, 8);
            hdr = chk_cfg_rd(ecam, bus, d, f, 0xC) >> 16 & 0xFF;
            n++;
            /* Baikal answers 104d:90d7..90de on every device from 0:3 on; only 0:20 is listed */
            if (!bus && d >= 3 && d != 0x14 && (id & 0xFFFF) == 0x104D) {
                alias++;
                continue;
            }
            dprintf("  %s %02x:%02x.%u %04x:%04x class %06x rev %02x hdr %02x\n", ecam ? "ECAM" : "CF8 ",
                    bus, d, f, id & 0xFFFF, id >> 16, cls >> 8, cls & 0xFF, hdr);
            if (!f && !(hdr & 0x80))
                break;
        }
    if (alias)
        dprintf("  %s (+%d Sony functions on devices 3..0x1f other than 0x14 not listed: southbridge aliases)\n",
                ecam ? "ECAM" : "CF8 ", alias);
    return n;
}

void chk_pci(int ecam_ok)
{
    u32 g0 = d_pci_rd(0, 1, 0, 0), c0 = d_pci_rd(0, 1, 0, 8), sb = d_pci_rd(0, 0x14, 4, 0);
    u32 g1 = 0xFFFFFFFF, c1 = 0;
    int n0, n1 = 0;

    dlog("PCI bus 0 through CF8/CFC:\n");
    n0 = chk_pci_scan(0, 0);
    rep_check("PCI-CF8", n0 > 0, "%d functions on bus 0, 0:1.0=%08x 0:20.4=%08x", n0, g0, sb);
    if (ecam_ok) {
        dlog("PCI bus 0 through ECAM 0xF8000000:\n");
        n1 = chk_pci_scan(0, 1);
        g1 = chk_cfg_rd(1, 0, 1, 0, 0);
        c1 = chk_cfg_rd(1, 0, 1, 0, 8);
        rep_check("PCI-ECAM", n1 > 0, "%d functions on bus 0, 0:1.0=%08x 0:20.4=%08x", n1, g1,
                  chk_cfg_rd(1, 0, 0x14, 4, 0));
    }
    rep_check("GPU-PCI", (g0 & 0xFFFF) == 0x1002 || (g1 & 0xFFFF) == 0x1002,
              "0:1.0 CF8=%08x class %06x, ECAM=%08x class %06x", g0, c0 >> 8, g1, c1 >> 8);
}

static u32 greg(u32 r)
{
    return *(volatile u32 *)(disp_va + chk_gpu_bar + (u64)r * 4);
}

u64 chk_gpu(void)
{
    u64 bar = 0, v;
    const char *src = "none";
    u32 loc, off, active = 0, en = 0;
    int ecam;

    chk_gpu_bar = 0;
    for (ecam = 0; ecam < 2 && !bar; ecam++) {
        u32 id;
        if (ecam && !disp_va)
            break;
        id = chk_cfg_rd(ecam, 0, 1, 0, 0);
        if ((id & 0xFFFF) != 0x1002)
            continue;
        bar = chk_cfg_rd(ecam, 0, 1, 0, 0x24) & ~0xFUL;
        if (bar) {
            u32 cmd = chk_cfg_rd(ecam, 0, 1, 0, 4);
            if (!(cmd & 2))
                chk_cfg_wr(ecam, 0, 1, 0, 4, (cmd & 0xFFFF) | 2);
            src = ecam ? "PCI BAR5 (ECAM)" : "PCI BAR5 (CF8)";
        }
    }
    if (d_opt_num("gpubase", &v) && v) {
        bar = v;
        src = "gpubase= option";
    } else if (!bar && (d_pci_rd(0, 0x14, 4, 0) & 0xFFFF) == 0x104D) {
        bar = CHK_GPU_FIXED;
        src = "fixed 0xE4800000 (GPU not in PCI)";
    }
    if (!bar || bar + 0x40000 > disp_map_limit) {
        rep_check("GPU-BAR", 0, "no GPU register BAR (%s)", src);
        return 0;
    }
    rep_check("GPU-BAR", 1, "%#lx from %s", bar, src);
    chk_gpu_bar = bar;
    loc = greg(mmMC_VM_FB_LOCATION);
    off = greg(mmMC_VM_FB_OFFSET);
    if (loc == 0xFFFFFFFF && greg(mmCRTC_CONTROL) == 0xFFFFFFFF) {
        rep_check("GPU-REGS", 0, "registers read all ones: GPU not answering");
        return 0;
    }
    rep_check("GPU-REGS", 1, "MC_VM_FB_LOCATION=%08x CRTC0_CONTROL=%08x", loc, greg(mmCRTC_CONTROL));
    rep_check("FB-LOCATION", loc && loc != 0xFFFFFFFF,
              "FB_LOCATION=%08x (base %#lx top %#lx) FB_OFFSET=%08x (vram %#lx) AGP bot/top/base=%08x/%08x/%08x",
              loc, (u64)(loc & 0xFFFF) << 24, (u64)(loc >> 16) << 24 | 0xFFFFFF, off, (u64)off << 22,
              greg(mmMC_VM_AGP_BOT), greg(mmMC_VM_AGP_TOP), greg(mmMC_VM_AGP_BASE));
    for (int i = 0; i < 6; i++) {
        u32 o = crtc_off[i], cc = greg(mmCRTC_CONTROL + o), ge = greg(mmGRPH_ENABLE + o);
        dprintf("  crtc%d CRTC_CONTROL=%08x GRPH_ENABLE=%08x GRPH_CONTROL=%08x surface=%08x %ux%u frames=%u\n",
                i, cc, ge, greg(mmGRPH_CONTROL + o), greg(mmGRPH_SURFACE_LO + o),
                greg(mmGRPH_X_END + o) & 0x7FFF, greg(mmGRPH_Y_END + o) & 0x7FFF, greg(mmCRTC_FRAME_COUNT + o));
        en += cc & 1;
        active += (cc & 1) && (ge & 1);
    }
    rep_check("CRTC", REP_INFO, "%u CRTCs enabled, %u with graphics plane (Orbis scanout %s)", en, active,
              active ? "still running" : "gone");
    return bar;
}
