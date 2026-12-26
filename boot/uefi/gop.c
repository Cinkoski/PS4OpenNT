/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * gop.c - EFI_GRAPHICS_OUTPUT_PROTOCOL over a linear 32 bpp framebuffer.
 *
 * Display backends, probed in this order:
 *  1. PS4 (Sony southbridge at 0:20.4, see ps4.c): ps4-kexec reset the GPU,
 *     so ps4/disp brings the display up from scratch (Liverpool DCE8 + DP +
 *     HDMI bridge over ICC) at 1080p60, 720p60 as fallback, and the GOP uses
 *     its linear 32 bpp scanout buffer in the VRAM carve-out.
 *  2. QEMU std-vga / bochs-display (1234:1111): DISPI mode 1024x768x32, or
 *     the gop=WxH mode.
 *  3. Nothing found: no GOP (LiberNT then stops at its boot splash).
 * There is one mode (the current one) in PixelBlueGreenRedReserved8BitPerColor
 * layout, which is also the BLT pixel layout, so Blt copies pixels unchanged.
 */
#include "stub.h"

const EFI_GUID gGopGuid = GUID_GOP;
EFI_GRAPHICS_OUTPUT_PROTOCOL g_gop;
EFI_HANDLE g_gop_handle;
UINT32 g_gop_width, g_gop_height;
static EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE gop_mode;
static EFI_GRAPHICS_OUTPUT_MODE_INFORMATION gop_info;
static UINT8 gop_pci_dev, gop_pci_fn;

static struct __attribute__((packed)) {
    EFI_DEVICE_PATH root;       /* PciRoot(0) */
    UINT32 hid, uid;
    EFI_DEVICE_PATH pci;        /* Pci(dev, fn) */
    UINT8 fn, dev;
    EFI_DEVICE_PATH end;
} gop_dp;

/* ------------------------------------------------------------ protocol ---- */

static UINT32 *px(UINTN x, UINTN y)
{
    return (UINT32 *)(UINTN)gop_mode.FrameBufferBase + y * gop_info.PixelsPerScanLine + x;
}

static int on_screen(UINTN x, UINTN y, UINTN w, UINTN h)
{
    return x <= gop_info.HorizontalResolution && w <= gop_info.HorizontalResolution - x &&
           y <= gop_info.VerticalResolution && h <= gop_info.VerticalResolution - y;
}

static void fill32(UINT32 *d, UINT32 v, UINTN n)
{
    __asm__ volatile("rep stosl" : "+D"(d), "+c"(n) : "a"(v) : "memory");
}

static EFI_STATUS EFIAPI gop_blt(EFI_GRAPHICS_OUTPUT_PROTOCOL *This, EFI_GRAPHICS_OUTPUT_BLT_PIXEL *buf,
                                 EFI_GRAPHICS_OUTPUT_BLT_OPERATION op, UINTN sx, UINTN sy, UINTN dx, UINTN dy,
                                 UINTN w, UINTN h, UINTN delta)
{
    UINT8 *b = (UINT8 *)buf;
    UINT32 v;

    DBG2("GOP: Blt(op %u, src %lu,%lu, dst %lu,%lu, %lux%lu, delta %lu)\n", op, sx, sy, dx, dy, w, h, delta);
    if (This != &g_gop || !w || !h || (op != EfiBltVideoToVideo && !buf))
        return EFI_INVALID_PARAMETER;
    if (!delta)
        delta = w * sizeof(UINT32);
    switch (op) {
    case EfiBltVideoFill:
        if (!on_screen(dx, dy, w, h))
            return EFI_INVALID_PARAMETER;
        memcpy(&v, buf, sizeof(v));
        for (UINTN y = 0; y < h; y++)
            fill32(px(dx, dy + y), v, w);
        break;
    case EfiBltVideoToBltBuffer:
        if (!on_screen(sx, sy, w, h))
            return EFI_INVALID_PARAMETER;
        for (UINTN y = 0; y < h; y++)
            memcpy(b + (dy + y) * delta + dx * 4, px(sx, sy + y), w * 4);
        break;
    case EfiBltBufferToVideo:
        if (!on_screen(dx, dy, w, h))
            return EFI_INVALID_PARAMETER;
        for (UINTN y = 0; y < h; y++)
            memcpy(px(dx, dy + y), b + (sy + y) * delta + sx * 4, w * 4);
        break;
    case EfiBltVideoToVideo:
        if (!on_screen(sx, sy, w, h) || !on_screen(dx, dy, w, h))
            return EFI_INVALID_PARAMETER;
        for (UINTN i = 0; i < h; i++) {
            UINTN y = dy > sy ? h - 1 - i : i;      /* overlapping: copy away from the destination */
            memmove(px(dx, dy + y), px(sx, sy + y), w * 4);
        }
        break;
    default:
        return EFI_INVALID_PARAMETER;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI gop_query_mode(EFI_GRAPHICS_OUTPUT_PROTOCOL *This, UINT32 mode, UINTN *size,
                                        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **info)
{
    EFI_STATUS st;

    DBG("GOP: QueryMode(%u)\n", mode);
    if (This != &g_gop || mode >= gop_mode.MaxMode || !size || !info)
        return EFI_INVALID_PARAMETER;
    if (EFI_ERROR(st = mm_alloc_pool(EfiBootServicesData, sizeof(gop_info), (void **)info)))
        return st;
    **info = gop_info;
    *size = sizeof(gop_info);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI gop_set_mode(EFI_GRAPHICS_OUTPUT_PROTOCOL *This, UINT32 mode)
{
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL black = { 0, 0, 0, 0 };
    EFI_STATUS st;

    DBG("GOP: SetMode(%u)\n", mode);
    if (This != &g_gop)
        return EFI_INVALID_PARAMETER;
    if (mode >= gop_mode.MaxMode)
        return EFI_UNSUPPORTED;
    st = gop_blt(This, &black, EfiBltVideoFill, 0, 0, 0, 0, gop_info.HorizontalResolution,
                 gop_info.VerticalResolution, 0);
#ifndef UNIT_TEST
    scr_repaint();
#endif
    return st;
}

void gop_setup(UINT64 fb, UINT32 width, UINT32 height, UINT32 pitch)
{
    memset(&gop_info, 0, sizeof(gop_info));
    gop_info.HorizontalResolution = width;
    gop_info.VerticalResolution = height;
    gop_info.PixelFormat = PixelBlueGreenRedReserved8BitPerColor;
    gop_info.PixelsPerScanLine = pitch;
    gop_mode.MaxMode = 1;
    gop_mode.Mode = 0;
    gop_mode.Info = &gop_info;
    gop_mode.SizeOfInfo = sizeof(gop_info);
    gop_mode.FrameBufferBase = fb;
    /* Exactly pitch * height * 4: LiberNT then trusts PixelsPerScanLine. */
    gop_mode.FrameBufferSize = (UINTN)pitch * height * 4;
    g_gop.QueryMode = gop_query_mode;
    g_gop.SetMode = gop_set_mode;
    g_gop.Blt = gop_blt;
    g_gop.Mode = &gop_mode;
}

void gop_install(void)
{
    EFI_STATUS st;

    if (!g_gop.Mode)
        return;
    gop_dp.root.Type = DP_ACPI;
    gop_dp.root.SubType = DP_ACPI_HID;
    gop_dp.root.Length[0] = 12;
    gop_dp.hid = 0x0A0341D0;            /* PNP0A03: PCI root bridge */
    gop_dp.uid = 0;
    gop_dp.pci.Type = DP_HARDWARE;
    gop_dp.pci.SubType = DP_HW_PCI;
    gop_dp.pci.Length[0] = 6;
    gop_dp.fn = gop_pci_fn;
    gop_dp.dev = gop_pci_dev;
    gop_dp.end.Type = DP_END;
    gop_dp.end.SubType = DP_END_ENTIRE;
    gop_dp.end.Length[0] = 4;

    g_gop_handle = NULL;
    st = efi_install_protocol(&g_gop_handle, (EFI_GUID *)&gGopGuid, 0, &g_gop);
    if (!EFI_ERROR(st))
        st = efi_install_protocol(&g_gop_handle, (EFI_GUID *)&gDevicePathGuid, 0, &gop_dp);
    /* Like the console splitter of EDK2 firmware: the console output handle has GOP too. */
    if (!EFI_ERROR(st) && g_con_handle)
        st = efi_install_protocol(&g_con_handle, (EFI_GUID *)&gGopGuid, 0, &g_gop);
    if (EFI_ERROR(st))
        kprintf("ERROR: GOP: cannot install the protocol: %s\n", st_str(st));
    DBG("GOP: handle %p, console handle %p\n", g_gop_handle, g_con_handle);
}

/* ------------------------------------------------------------ hardware ---- */
#ifndef UNIT_TEST

/* First function on bus 0 with (id & mask) == want and base class `cls` (0xFF: any). */
static int pci_find(UINT32 want, UINT32 mask, UINT32 cls, UINT32 *pd, UINT32 *pf)
{
    for (UINT32 d = 0; d < 32; d++)
        for (UINT32 f = 0; f < 8; f++) {
            UINT32 id = pci_cfg_read32(0, d, f, 0);
            if (id == 0xFFFFFFFF) {
                if (!f)
                    break;
                continue;
            }
            if ((id & mask) == want && (cls == 0xFF || pci_cfg_read32(0, d, f, 8) >> 24 == cls)) {
                *pd = d;
                *pf = f;
                return 1;
            }
            if (!f && !(pci_cfg_read32(0, d, 0, 0xC) & 0x800000))
                break;          /* single-function device */
        }
    return 0;
}

static void pci_enable(UINT32 d, UINT32 f, UINT32 bits)
{
    UINT32 cmd = pci_cfg_read32(0, d, f, 4) & 0xFFFF;   /* status bits are write-1-to-clear */

    if ((cmd & bits) != bits)
        pci_cfg_write32(0, d, f, 4, cmd | bits);
}

/* --- QEMU: Bochs DISPI interface (MMIO at BAR2 + 0x500, or I/O ports 0x1CE/0x1CF) --- */
static volatile UINT16 *dispi;

static UINT16 dispi_rd(UINT16 i)
{
    if (dispi)
        return dispi[i];
    outw(0x1CE, i);
    return inw(0x1CF);
}

static void dispi_wr(UINT16 i, UINT16 v)
{
    if (dispi) {
        dispi[i] = v;
    } else {
        outw(0x1CE, i);
        outw(0x1CF, v);
    }
}

static int dispi_set_mode(UINT32 w, UINT32 h)
{
    dispi_wr(4, 0);                     /* disable */
    dispi_wr(1, (UINT16)w);
    dispi_wr(2, (UINT16)h);
    dispi_wr(3, 32);
    dispi_wr(4, 0x41);                  /* enable, linear framebuffer */
    dispi_wr(6, (UINT16)w);             /* virtual size and offset: std-vga sets them on enable, */
    dispi_wr(7, (UINT16)h);             /* bochs-display does not */
    dispi_wr(8, 0);
    dispi_wr(9, 0);
    return dispi_rd(1) == w && dispi_rd(2) == h && dispi_rd(3) == 32 && dispi_rd(6) >= w;
}

static int bochs_probe(void)
{
    UINT32 w = 1024, h = 768, d, f, bar0, bar2, vga;
    UINT64 fb, vram;
    int set = 0;

    if (!pci_find(0x11111234, 0xFFFFFFFF, 0xFF, &d, &f))
        return 0;
    pci_enable(d, f, 3);
    vga = pci_cfg_read32(0, d, f, 8) >> 16 == 0x0300;
    bar0 = pci_cfg_read32(0, d, f, 0x10);
    fb = bar0 & ~0xFULL;
    if ((bar0 & 6) == 4)
        fb |= (UINT64)pci_cfg_read32(0, d, f, 0x14) << 32;
    bar2 = pci_cfg_read32(0, d, f, 0x18);
    dispi = !(bar2 & 1) && (bar2 & ~0xFu) ? (volatile UINT16 *)(UINTN)((bar2 & ~0xFu) + 0x500) : NULL;
    kprintf("GOP: QEMU %s at 0:%u.%u, framebuffer 0x%lx, DISPI %s\n", vga ? "std-vga" : "bochs-display", d, f,
            fb, dispi ? "MMIO" : "I/O ports");
    vram = (!dispi && !vga) || (dispi_rd(0) & 0xFFF0) != 0xB0C0 ? 0 : (UINT64)dispi_rd(0xA) << 16;
    if (!fb || fb + w * h * 4 > g_map_limit || vram < w * h * 4) {
        kputs("GOP: no usable DISPI interface\n");
        return 0;
    }
    if (g_gop_width) {
        UINT64 size = (UINT64)g_gop_width * g_gop_height * 4;
        if (g_gop_width >= 640 && g_gop_height >= 480 && g_gop_width <= 8192 && g_gop_height <= 8192 &&
            size <= vram && fb + size <= g_map_limit && dispi_set_mode(g_gop_width, g_gop_height)) {
            w = g_gop_width;
            h = g_gop_height;
            set = 1;
        } else {
            kprintf("GOP: mode %ux%u (gop=) not possible, using %ux%u\n", g_gop_width, g_gop_height, w, h);
        }
    }
    if (!set && !dispi_set_mode(w, h)) {
        kputs("GOP: DISPI mode set failed\n");
        return 0;
    }
    gop_pci_dev = (UINT8)d;
    gop_pci_fn = (UINT8)f;
    gop_setup(fb, w, h, dispi_rd(6));
    memset((void *)(UINTN)fb, 0, gop_mode.FrameBufferSize);
    return 1;
}
#endif

void gop_probe(void)
{
    int ok = 0;

#ifndef UNIT_TEST
    ok = ps4_gop_probe(&gop_pci_dev, &gop_pci_fn) || bochs_probe();
#endif
    if (!ok) {
        kputs("GOP: no supported display, no GraphicsOutput protocol\n");
        return;
    }
    kprintf("GOP: %ux%u, %u pixels per scan line, framebuffer 0x%lx-0x%lx\n", gop_info.HorizontalResolution,
            gop_info.VerticalResolution, gop_info.PixelsPerScanLine, gop_mode.FrameBufferBase,
            gop_mode.FrameBufferBase + gop_mode.FrameBufferSize - 1);
#ifndef UNIT_TEST
    ps4_mon_probe(gop_mode.FrameBufferBase, gop_mode.FrameBufferSize, gop_info.PixelsPerScanLine * 4);
#endif
}
