/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * usbdiag.c - USB state report and hand-over, run once before the OS loader.
 *
 * PS4 (Baikal): USB function 0:20.7 (104D:90DE) holds two xHCI controllers,
 * BAR0 and BAR4 (BAR2 is AHCI, left alone). As PS4 Linux (sb-icc.c,
 * xhci-aeolia.c): USB power on through ICC (5:0x11 query, 5:0x10 on).
 * Disable MSI for polled operation, take each controller from the BIOS
 * (USB legacy capability), then stop and reset it before programming new rings.
 * Elsewhere (QEMU): the same for every xHCI (class 0C/03/30) on bus 0.
 * The log answers which controller has which ports, the scratchpad count and
 * what is connected (PORTSC before and after the reset).
 */
#include "stub.h"
#include "ps4disp.h"
#include "ps4/disp/icc.h"

#define SB_DEV      0x14
#define XHCI_FN     7
static xhci_ctrl_t g_xhci[MAX_XHCI_CONTROLLERS];
static UINTN g_nxhci;

static void record_xhci(const char *name, UINT64 base)
{
    UINTN n;
    if (g_nxhci >= ARRAY_SIZE(g_xhci))
        return;
    n = strlen(name);
    if (n >= sizeof(g_xhci[0].name))
        n = sizeof(g_xhci[0].name) - 1;
    memcpy(g_xhci[g_nxhci].name, name, n);
    g_xhci[g_nxhci].name[n] = 0;
    g_xhci[g_nxhci].base = base;
    g_nxhci++;
}

UINTN usb_xhci_list(const xhci_ctrl_t **out)
{
    if (out)
        *out = g_xhci;
    return g_nxhci;
}

static UINT64 va(UINT64 phys)
{
    return g_uc_alias ? g_uc_alias + phys : phys;
}

static UINT32 rd(UINT64 phys) { return mmio_read32(va(phys)); }
static void wr(UINT64 phys, UINT32 v) { mmio_write32(va(phys), v); }

static int wait32(UINT64 a, UINT32 mask, UINT32 want, UINT64 ms)
{
    UINT64 t0 = rdtsc();

    while ((rd(a) & mask) != want) {
        if (rdtsc() - t0 > tsc_us(ms * 1000))
            return 0;
        uart_poll();
        cpu_relax();
    }
    return 1;
}

static UINT64 pci_bar(UINT32 dev, UINT32 fn, UINT32 reg)
{
    UINT32 lo = pci_cfg_read32(0, dev, fn, reg);
    UINT64 base = lo & ~0xFULL;

    if (lo & 1)
        return 0;
    if (((lo >> 1) & 3) == 2)
        base |= (UINT64)pci_cfg_read32(0, dev, fn, reg + 4) << 32;
    return base;
}

static void pci_caps(UINT32 dev, UINT32 fn, int msi_off)
{
    UINT32 p, v, n = 0;

    if (!(pci_cfg_read32(0, dev, fn, 4) & (1U << 20)))
        return;
    DBG("usb:   0:%u.%u caps:", dev, fn);
    for (p = pci_cfg_read32(0, dev, fn, 0x34) & 0xFC; p >= 0x40 && n < 24; p = (v >> 8) & 0xFC, n++) {
        v = pci_cfg_read32(0, dev, fn, p);
        DBG(" %02x@%02x=%08x", v & 0xFF, p, v);
        if (msi_off && (v & 0xFF) == 0x05 && (v & (1U << 16)))
            pci_cfg_write32(0, dev, fn, p, v & ~(1U << 16));
        if (msi_off && (v & 0xFF) == 0x11 && (v & (1U << 31)))
            pci_cfg_write32(0, dev, fn, p, v & ~(1U << 31));
    }
    DBG("%s", msi_off ? " (MSI/MSI-X now off)\n" : "\n");
}

static void ports(UINT64 op, UINT32 n, int all)
{
    for (UINT32 i = 0; i < n && i < 64; i++) {
        UINT32 v = rd(op + 0x400 + 0x10 * i);
        if (!all && !(v & 1))
            continue;
        kprintf("usb:     port %2u PORTSC %08x%s power %u link %u speed %u\n", i + 1, v,
                v & 1 ? " CONNECTED" : "", (v >> 9) & 1, (v >> 5) & 0xF, (v >> 10) & 0xF);
    }
}

/* Report one controller, take it from the BIOS, stop and reset it. */
static EFI_STATUS xhci(const char *name, UINT64 base)
{
    UINT32 cap, hcc1, off, v, guard;

    if (!base || base >= g_map_limit) {
        kprintf("usb: %s: BAR 0x%lx unusable\n", name, base);
        return EFI_SUCCESS;
    }
    cap = rd(base);
    if (cap == 0xFFFFFFFF || !(cap & 0xFF)) {
        kprintf("usb: %s at 0x%lx: not responding (%08x)\n", name, base, cap);
        return EFI_SUCCESS;
    }
    UINT64 op = base + (cap & 0xFF);
    hcc1 = rd(base + 0x10);
    if (g_debug) {
        UINT32 hcs1 = rd(base + 4), hcs2 = rd(base + 8);
        UINT32 sp = ((hcs2 >> 21) & 0x1F) << 5 | hcs2 >> 27;
        kprintf("usb: %s at 0x%lx: xHCI %x.%02x, %u ports, %u slots, %u interrupters, %u scratchpads, AC64 %u, "
                "CSZ %u, PPC %u\n", name, base, cap >> 24, (cap >> 16) & 0xFF, hcs1 >> 24, hcs1 & 0xFF,
                (hcs1 >> 8) & 0x7FF, sp, hcc1 & 1, (hcc1 >> 2) & 1, (hcc1 >> 3) & 1);
        kprintf("usb:   HCSPARAMS %08x %08x %08x HCCPARAMS %08x %08x DBOFF %x RTSOFF %x\n", hcs1, hcs2,
                rd(base + 0xC), hcc1, rd(base + 0x1C), rd(base + 0x14), rd(base + 0x18));
        kprintf("usb:   USBCMD %08x USBSTS %08x PAGESIZE %x CONFIG %08x DCBAAP %08x%08x CRCR %08x\n",
                rd(op), rd(op + 4), rd(op + 8), rd(op + 0x38), rd(op + 0x34), rd(op + 0x30), rd(op + 0x18));
    }

    for (off = (hcc1 >> 16) << 2, guard = 0; off && guard < 32; guard++) {
        v = rd(base + off);
        if (v == 0xFFFFFFFF)
            break;
        if ((v & 0xFF) == 1) {
            DBG("usb:   ext cap @%x legacy %08x ctl %08x\n", off, v, rd(base + off + 4));
            if (v & (1U << 16)) {
                wr(base + off, v | 1U << 24);
                if (wait32(base + off, 1U << 16, 0, 1000)) {
                    DBG("usb:   BIOS let go\n");
                } else {
                    wr(base + off, (v | 1U << 24) & ~(1U << 16));
                    kputs("usb:   BIOS did NOT let go, forced handover\n");
                }
            } else {
                wr(base + off, v | 1U << 24);
            }
            /* As Linux: SMI enables off, SMI events cleared, reserved bits kept */
            wr(base + off + 4, (rd(base + off + 4) & ((0x7U << 1) | (0xFFU << 5) | (0x7U << 17))) | 0x7U << 29);
        } else if (g_debug && (v & 0xFF) == 2) {
            UINT32 ps = rd(base + off + 8);
            kprintf("usb:   ext cap @%x protocol USB %x.%02x ports %u-%u (%08x %08x %08x)\n", off, v >> 24,
                    (v >> 16) & 0xFF, ps & 0xFF, (ps & 0xFF) + ((ps >> 8) & 0xFF) - 1, v, rd(base + off + 4), ps);
        } else {
            DBG("usb:   ext cap @%x id %u: %08x\n", off, v & 0xFF, v);
        }
        if (!((v >> 8) & 0xFF))
            break;
        off += ((v >> 8) & 0xFF) << 2;
    }
    if (g_debug) {
        kputs("usb:   ports before the reset:\n");
        ports(op, rd(base + 4) >> 24, 1);
    }
    EFI_STATUS st = usb_xhci_reset(name, op);
    if (EFI_ERROR(st))
        return st;
    record_xhci(name, base);
    if (g_debug) {
        kprintf("usb:   reset done: USBCMD %08x USBSTS %08x\n", rd(op), rd(op + 4));
        kputs("usb:   connected ports immediately after the reset:\n");
        ports(op, rd(base + 4) >> 24, 0);
    }
    return EFI_SUCCESS;
}

static EFI_STATUS ps4_usb(int warm)
{
    UINT8 r[32];
    UINT32 cmd;
    EFI_STATUS st;
    int k;

    if (!icc.ok && !icc_init(g_map_limit, g_uc_alias))
        kputs("usb: ICC not available, USB power state unknown\n");
    if (icc.ok) {
        memset(r, 0, sizeof(r));
        k = icc_cmd(5, 0x11, 0, 0, r, sizeof(r), 1000);
        if (g_debug) {
            kprintf("usb: ICC USB status: %d bytes:", k);
            for (int i = 0; i < k && i < 8; i++)
                kprintf(" %02x", r[i]);
            kputs("\n");
        }
        if (k < 3 || !r[2]) {
            UINT8 on = 1;
            k = icc_cmd(5, 0x10, &on, 1, r, sizeof(r), 1000);
            kprintf("usb: ICC USB power on: %d (%02x %02x %02x)\n", k, r[0], r[1], r[2]);
            udelay(100000);
        }
    }

    for (UINT32 fn = 0; g_debug && fn < 8; fn++) {
        kprintf("usb: 0:20.%u %08x class %06x cmd %08x BAR %08x %08x %08x %08x %08x %08x int %08x\n", fn,
                pci_cfg_read32(0, SB_DEV, fn, 0), pci_cfg_read32(0, SB_DEV, fn, 8) >> 8,
                pci_cfg_read32(0, SB_DEV, fn, 4), pci_cfg_read32(0, SB_DEV, fn, 0x10),
                pci_cfg_read32(0, SB_DEV, fn, 0x14), pci_cfg_read32(0, SB_DEV, fn, 0x18),
                pci_cfg_read32(0, SB_DEV, fn, 0x1C), pci_cfg_read32(0, SB_DEV, fn, 0x20),
                pci_cfg_read32(0, SB_DEV, fn, 0x24), pci_cfg_read32(0, SB_DEV, fn, 0x3C));
        pci_caps(SB_DEV, fn, 0);
    }
    if (pci_cfg_read32(0, SB_DEV, XHCI_FN, 0) != 0x90DE104D) {
        kputs("usb: no Baikal USB function 104d:90de at 0:20.7\n");
        return warm ? EFI_DEVICE_ERROR : EFI_SUCCESS;
    }
    cmd = pci_cfg_read32(0, SB_DEV, XHCI_FN, 4) & 0xFFFF;
    /* BAR2's AHCI controller shares this command register. */
    pci_cfg_write32(0, SB_DEV, XHCI_FN, 4, cmd | 2U);
    pci_caps(SB_DEV, XHCI_FN, 1);
    st = xhci("0:20.7 BAR0 (LiberNT 0:20.7)", pci_bar(SB_DEV, XHCI_FN, 0x10));
    if (!EFI_ERROR(st))
        st = xhci("0:20.7 BAR4 (LiberNT 0:21.0)", pci_bar(SB_DEV, XHCI_FN, 0x20));
    if (warm && !EFI_ERROR(st) && g_nxhci != 2) {
        kputs("usb: warm restart could not reset both Baikal xHCI controllers\n");
        return EFI_DEVICE_ERROR;
    }
    if (!EFI_ERROR(st))
        pci_cfg_write32(0, SB_DEV, XHCI_FN, 4, cmd | 6U);
    return st;
}

EFI_STATUS usb_diag(int warm)
{
    char name[16];
    int found = 0;

    if (g_ps4_sb)
        return ps4_usb(warm);
    for (UINT32 dev = 0; dev < 32; dev++)
        for (UINT32 fn = 0; fn < 8; fn++) {
            UINT32 id = pci_cfg_read32(0, dev, fn, 0);
            if ((id & 0xFFFF) == 0xFFFF) {
                if (!fn)
                    break;
                continue;
            }
            if (pci_cfg_read32(0, dev, fn, 8) >> 8 != 0x0C0330)
                continue;
            UINT32 cmd = pci_cfg_read32(0, dev, fn, 4) & 0xFFFF;
            DBG("usb: xHCI %04x:%04x at 0:%u.%u cmd %04x\n", id & 0xFFFF, id >> 16, dev, fn, cmd);
            pci_cfg_write32(0, dev, fn, 4, cmd | 2U);
            pci_caps(dev, fn, 1);
            name[0] = '0', name[1] = ':', name[2] = '0' + dev / 10, name[3] = '0' + dev % 10;
            name[4] = '.', name[5] = '0' + fn, name[6] = 0;
            EFI_STATUS st = xhci(name, pci_bar(dev, fn, 0x10));
            if (EFI_ERROR(st))
                return st;
            pci_cfg_write32(0, dev, fn, 4, cmd | 6U);
            found++;
        }
    if (!found)
        DBG("usb: no xHCI on bus 0\n");
    return EFI_SUCCESS;
}
