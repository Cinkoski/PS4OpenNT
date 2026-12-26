/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * hdmi.c - PS4 HDMI smoke test (payload for ps4-kexec, like test/hello.bin).
 *
 * It does not initialise the display pipeline itself, because that needs the
 * full DCE8 + DP link training + MN864729 bridge setup over ICC (see
 * linux drivers/gpu/drm/amd/amdgpu/ps4_bridge.c). It reuses the mode that
 * Orbis left running:
 *   1. find the Liverpool/Gladius GPU (1002:992x), map its register BAR5
 *      (on a PS4 without a visible GPU: fixed 0xE4800000 like ps4-kexec);
 *   2. find an active CRTC (CRTC_MASTER_EN + GRPH_ENABLE) and read its
 *      scanout surface (GRPH_PRIMARY_SURFACE_ADDRESS, PITCH, X/Y_END);
 *   3. translate the MC address to a physical address (FB / AGP aperture);
 *   4. fill the whole surface with one colour, which works whatever the
 *      tiling mode is, then switch the surface to linear and draw text.
 * Everything is logged to the PS4 UART (or COM1 under QEMU).
 *
 * Kernel command line options: "nolinear" (fill only), "crtc=N".
 *
 * ps4/diag includes this file and defines HDMI_STAGE() to report progress;
 * hdmi_main() returns one of the HDMI_RES_* codes.
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;

#define HDMI_RES_NO_GPU     1
#define HDMI_RES_NO_BAR     2
#define HDMI_RES_NO_CRTC    3
#define HDMI_RES_UNUSABLE   4
#define HDMI_RES_DRAWN      5
#define HDMI_RES_DEAD       6   /* register BAR reads all ones */

#define PS4_GPU_MMIO 0xE4800000UL   /* GPU register BAR as ps4-kexec uses it */

#define HDMI_ST_PAGING      2   /* own page tables live */
#define HDMI_ST_GPU         3   /* GPU found, register BAR mapped */
#define HDMI_ST_CRTC        4   /* CRTC registers read; arg = active CRTCs */

#ifndef HDMI_STAGE
#define HDMI_STAGE(st, arg) do { } while (0)
#endif

#define UC_ALIAS 0x8000000000UL     /* PML4[1]: uncached alias of 0-512 GiB */

#include "../disp/uart.h"

/* DCE 8 / GMC 7 register indices (dword), from amdgpu dce_8_0_d.h / gmc_7_1_d.h */
#define mmCRTC_CONTROL                      0x1b9c
#define mmCRTC_STATUS_FRAME_COUNT           0x1ba6
#define mmGRPH_ENABLE                       0x1a00
#define mmGRPH_CONTROL                      0x1a01
#define mmGRPH_PRIMARY_SURFACE_ADDRESS      0x1a04
#define mmGRPH_PITCH                        0x1a06
#define mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH 0x1a07
#define mmGRPH_SURFACE_OFFSET_X             0x1a09
#define mmGRPH_SURFACE_OFFSET_Y             0x1a0a
#define mmGRPH_X_START                      0x1a0b
#define mmGRPH_Y_START                      0x1a0c
#define mmGRPH_X_END                        0x1a0d
#define mmGRPH_Y_END                        0x1a0e
#define mmGRPH_UPDATE                       0x1a11
#define mmMC_VM_FB_LOCATION                 0x809
#define mmMC_VM_AGP_TOP                     0x80a
#define mmMC_VM_AGP_BOT                     0x80b
#define mmMC_VM_AGP_BASE                    0x80c
#define mmMC_VM_SYSTEM_APERTURE_LOW_ADDR    0x80d
#define mmMC_VM_SYSTEM_APERTURE_HIGH_ADDR   0x80e
#define mmMC_VM_FB_OFFSET                   0x81a

#define GRPH_ARRAY_MODE_SHIFT   20
#define GRPH_ARRAY_MODE_MASK    (0xFu << GRPH_ARRAY_MODE_SHIFT)
#define GRPH_ARRAY_LINEAR_ALIGNED 1
#define GRPH_UPDATE_PENDING     0x4

static const u32 crtc_off[6] = {
    0x1b7c - 0x1b7c, 0x1e7c - 0x1b7c, 0x417c - 0x1b7c,
    0x447c - 0x1b7c, 0x477c - 0x1b7c, 0x4a7c - 0x1b7c,
};

/* ------------------------------------------------------------ low level ---- */

static inline void outl(u16 p, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
static inline u32 inl(u16 p) { u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static inline u64 rdtsc(void) { u32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return (u64)hi << 32 | lo; }
static inline void cpuid(u32 l, u32 *a, u32 *b, u32 *c, u32 *d)
{
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(l), "c"(0));
}

void *memset(void *d, int c, unsigned long n)
{
    u8 *p = d;
    while (n--)
        *p++ = (u8)c;
    return d;
}

static void delay_ms(u64 ms)    /* Jaguar TSC ~1.6 GHz; a rough delay is enough */
{
    u64 t = rdtsc();
    while (rdtsc() - t < ms * 1600000)
        __asm__ volatile("pause");
}

static u32 pci_rd(u32 b, u32 d, u32 f, u32 r)
{
    outl(0xCF8, 0x80000000u | b << 16 | d << 11 | f << 8 | (r & 0xFC));
    return inl(0xCFC);
}

static void pci_wr(u32 b, u32 d, u32 f, u32 r, u32 v)
{
    outl(0xCF8, 0x80000000u | b << 16 | d << 11 | f << 8 | (r & 0xFC));
    outl(0xCFC, v);
}

/* Everything printed is also kept here and drawn on screen (no UART needed);
 * the older half is dropped when it is full. */
static char logbuf[16384];
static u32 loglen;

static void puts_(const char *s)
{
    for (const char *p = s; *p; p++) {
        if (loglen == sizeof(logbuf)) {
            for (u32 i = 0; i < sizeof(logbuf) / 2; i++)
                logbuf[i] = logbuf[i + sizeof(logbuf) / 2];
            loglen = sizeof(logbuf) / 2;
        }
        logbuf[loglen++] = *p;
    }
    uart_log(s);
}

static void puthex(u64 v)
{
    char b[19];
    int i = 18;
    b[i] = 0;
    do {
        b[--i] = "0123456789abcdef"[v & 15];
        v >>= 4;
    } while (v);
    b[--i] = 'x';
    b[--i] = '0';
    puts_(&b[i]);
}

static void putdec(u64 v)
{
    char b[21];
    int i = 20;
    b[i] = 0;
    do {
        b[--i] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    puts_(&b[i]);
}

static void kv(const char *k, u64 v)
{
    puts_(k);
    puts_("=");
    puthex(v);
    puts_(" ");
}

/* ---------------------------------------------------------------- paging ---- */

static u64 pml4[512] __attribute__((aligned(4096)));
static u64 pdpt[2][512] __attribute__((aligned(4096)));
static u64 pd[2][16][512] __attribute__((aligned(4096)));

#define PTE_P   0x01
#define PTE_RW  0x02
#define PTE_PWT 0x08
#define PTE_PCD 0x10
#define PTE_PS  0x80

/* PML4[0]: identity WB, PML4[1]: identity UC at +512 GiB (MMIO, scanout). */
static u64 setup_paging(void)
{
    u32 a, b, c, d;
    u64 limit;
    int big;

    cpuid(0x80000001, &a, &b, &c, &d);
    big = (d >> 26) & 1;
    for (int m = 0; m < 2; m++) {
        u64 attr = PTE_P | PTE_RW | (m ? PTE_PCD | PTE_PWT : 0);
        pml4[m] = (u64)pdpt[m] | PTE_P | PTE_RW;
        if (big) {
            for (u64 i = 0; i < 512; i++)
                pdpt[m][i] = i << 30 | attr | PTE_PS;
        } else {
            for (u64 g = 0; g < 16; g++) {
                pdpt[m][g] = (u64)pd[m][g] | PTE_P | PTE_RW;
                for (u64 i = 0; i < 512; i++)
                    pd[m][g][i] = g << 30 | i << 21 | attr | PTE_PS;
            }
        }
    }
    __asm__ volatile("mov %0, %%cr3" :: "r"((u64)pml4) : "memory");
    limit = big ? 512UL << 30 : 16UL << 30;
    return limit;
}

/* ------------------------------------------------------------------ font ---- */

#include "font8x8.h"

static int glyph_px(char c, u32 gx, u32 gy)
{
    return (font8x8_basic[(u8)c & 0x7F][gy] >> gx) & 1;
}

/* --------------------------------------------------------------- display ---- */

static volatile u32 *mmio;

static u32 rreg(u32 r) { return mmio[r]; }
static void wreg(u32 r, u32 v) { mmio[r] = v; }

static int find_gpu(u32 *bdf)
{
    for (u32 d = 0; d < 32; d++)
        for (u32 f = 0; f < 8; f++) {
            u32 id = pci_rd(0, d, f, 0), cls = pci_rd(0, d, f, 8);
            if ((id & 0xFFFF) == 0x1002 && cls >> 24 == 0x03) {
                *bdf = d << 3 | f;
                puts_("gpu: 0:");
                putdec(d);
                puts_(".");
                putdec(f);
                kv(" id", id);
                kv("class", cls >> 8);
                puts_("\n");
                return 1;
            }
            if (!f && !((pci_rd(0, d, 0, 0xC) >> 16) & 0x80))
                break;      /* not multi-function */
        }
    return 0;
}

static u64 mc_to_phys(u64 mc)
{
    u32 loc = rreg(mmMC_VM_FB_LOCATION);
    u64 fb_base = (u64)(loc & 0xFFFF) << 24, fb_top = (u64)(loc >> 16) << 24 | 0xFFFFFF;
    u64 fb_off = (u64)rreg(mmMC_VM_FB_OFFSET) << 22;
    u64 agp_bot = (u64)rreg(mmMC_VM_AGP_BOT) << 22, agp_top = (u64)rreg(mmMC_VM_AGP_TOP) << 22 | 0x3FFFFF;
    u64 agp_base = (u64)rreg(mmMC_VM_AGP_BASE) << 22;

    kv("fb_loc", loc);
    kv("fb_base", fb_base);
    kv("fb_top", fb_top);
    kv("fb_off", fb_off);
    puts_("\n");
    kv("agp_bot", agp_bot);
    kv("agp_top", agp_top);
    kv("agp_base", agp_base);
    kv("sys_ap_lo", (u64)rreg(mmMC_VM_SYSTEM_APERTURE_LOW_ADDR) << 12);
    kv("sys_ap_hi", (u64)rreg(mmMC_VM_SYSTEM_APERTURE_HIGH_ADDR) << 12);
    puts_("\n");

    if (loc && mc >= fb_base && mc <= fb_top) {
        puts_("surface in FB aperture\n");
        return mc - fb_base + fb_off;
    }
    if (agp_top > agp_bot && mc >= agp_bot && mc <= agp_top) {
        puts_("surface in AGP aperture\n");
        return mc - agp_bot + agp_base;
    }
    puts_("surface outside FB/AGP: assuming physical\n");
    return mc;
}

static int opt(const char *cmd, const char *name, const char **val)
{
    for (const char *p = cmd; p && *p; ) {
        while (*p == ' ')
            p++;
        const char *w = p, *n = name;
        while (*n && *w == *n)
            w++, n++;
        if (!*n && (*w == ' ' || *w == 0 || *w == '=')) {
            if (val)
                *val = *w == '=' ? w + 1 : 0;
            return 1;
        }
        while (*p && *p != ' ')
            p++;
    }
    return 0;
}

/* Wait n frames of an active CRTC: independent of the CPU clock (1.6 GHz
 * on fat/slim, 2.13 GHz on Pro). Falls back to a TSC loop if it is stuck. */
static void wait_frames(u32 crtc, u32 n)
{
    u32 f0 = rreg(mmCRTC_STATUS_FRAME_COUNT + crtc);
    u64 t = rdtsc();
    while (rreg(mmCRTC_STATUS_FRAME_COUNT + crtc) - f0 < n)
        if (rdtsc() - t > (u64)n * 60000000)    /* > ~25-37 ms per frame */
            break;
}

/* Colour 0xRRGGBB in the surface's pixel format; 0 = unsupported. */
static int pack(u32 ctl, u32 rgb, u64 *out)
{
    u32 depth = ctl & 3, fmt = (ctl >> 8) & 7;
    u64 r = rgb >> 16 & 0xFF, g = rgb >> 8 & 0xFF, b = rgb & 0xFF;

    if (depth == 2 && fmt == 0) {                       /* ARGB8888 */
        *out = 0xFF000000u | rgb;
        return 4;
    }
    if (depth == 2 && (fmt == 1 || fmt == 3)) {         /* ARGB2101010 */
        *out = 3u << 30 | (r * 1023 / 255) << 20 | (g * 1023 / 255) << 10 | b * 1023 / 255;
        return 4;
    }
    if (depth == 2 && (fmt == 4 || fmt == 5)) {         /* BGRA1010102 */
        *out = (b * 1023 / 255) << 22 | (g * 1023 / 255) << 12 | (r * 1023 / 255) << 2 | 3;
        return 4;
    }
    if (depth == 1 && fmt == 1) {                       /* RGB565 */
        *out = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
        return 2;
    }
    if (depth == 3 && fmt == 0) {                       /* ARGB16161616 */
        *out = 0xFFFFUL << 48 | (r * 257) << 32 | (g * 257) << 16 | b * 257;
        return 8;
    }
    return 0;
}

static void put_px(volatile u8 *fb, u64 idx, int bpp, u64 v)
{
    if (bpp == 4)
        ((volatile u32 *)fb)[idx] = (u32)v;
    else if (bpp == 2)
        ((volatile u16 *)fb)[idx] = (u16)v;
    else
        ((volatile u64 *)fb)[idx] = v;
}

#define MAX_DONE 6

/* On-screen copy of the log, on the first surface that got text. */
static struct {
    volatile u8 *fb;
    u64 base, fg, bg;
    u32 pitch, s, x, y, cols, rows;
    int bpp;
} con;

static void con_cell(u32 row, u32 col, char c)
{
    u32 s = con.s;
    for (u32 gy = 0; gy < 8 * s; gy++) {
        u64 line = con.base + (u64)(con.y + row * 8 * s + gy) * con.pitch + con.x + col * 8 * s;
        for (u32 gx = 0; gx < 8 * s; gx++)
            put_px(con.fb, line + gx, con.bpp, glyph_px(c, gx / s, gy / s) ? con.fg : con.bg);
    }
}

/* Wraps at con.cols and shows the last con.rows lines. */
static void con_render(void)
{
    u32 lines = 1, col = 0, skip, row = 0;

    if (!con.fb || !con.cols || !con.rows)
        return;
    for (u32 i = 0; i < loglen; i++) {
        if (logbuf[i] == '\n' || ++col == con.cols) {
            lines++;
            col = 0;
        }
    }
    skip = lines > con.rows ? lines - con.rows : 0;
    col = 0;
    for (u32 i = 0, l = 0; i < loglen && row < con.rows; i++) {
        char c = logbuf[i];
        if (c == '\n') {
            if (l >= skip) {
                while (col < con.cols)
                    con_cell(row, col++, ' ');
                row++;
            }
            l++;
            col = 0;
            continue;
        }
        if (l >= skip)
            con_cell(row, col, c >= 0x20 && c < 0x7F ? c : '?');
        if (++col == con.cols) {
            if (l >= skip)
                row++;
            l++;
            col = 0;
        }
    }
    __asm__ volatile("wbinvd" ::: "memory");
}

static void draw_text(volatile u8 *fb, u64 base, u32 pitch, u32 w, u32 h, int bpp, u64 bg, u64 fg, u64 frame)
{
    static const char msg[] = "HELLO PS4!";
    u32 n = sizeof(msg) - 1, s = w / (n * 8 + 4), x0, y0 = 16;

    if (s > (h / 4) / 8)
        s = (h / 4) / 8;
    if (!s)
        s = 1;
    x0 = (w - n * 8 * s) / 2;
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) {
            u64 c = bg;
            if (y < 8 || y >= h - 8 || x < 8 || x >= w - 8)
                c = frame;          /* yellow frame marks the visible area */
            else if (y >= y0 && y < y0 + 8 * s && x >= x0 && x < x0 + n * 8 * s) {
                if (glyph_px(msg[(x - x0) / (8 * s)], (x - x0) / s % 8, (y - y0) / s))
                    c = fg;
            }
            put_px(fb, base + (u64)y * pitch + x, bpp, c);
        }
    if (!con.fb) {
        con.fb = fb;
        con.base = base;
        con.pitch = pitch;
        con.bpp = bpp;
        con.fg = fg;
        con.bg = bg;
        con.s = w >= 960 ? w / 960 : 1;
        con.x = 16;
        con.y = y0 + 8 * s + 16;
        con.cols = (w - 32) / (8 * con.s);
        con.rows = (h - con.y - 16) / (8 * con.s);
    }
    __asm__ volatile("wbinvd" ::: "memory");
    puts_("text drawn\n");
    con_render();
}

/* Returns 1 if the surface was filled. */
static int draw_crtc(u32 i, const char *cmd, u64 limit, u64 *done, int *ndone)
{
    u32 o = crtc_off[i];
    u32 ctl = rreg(mmGRPH_CONTROL + o);
    u32 pitch = rreg(mmGRPH_PITCH + o) & 0x7FFF;
    u32 xs = rreg(mmGRPH_X_START + o) & 0x7FFF, ys = rreg(mmGRPH_Y_START + o) & 0x7FFF;
    u32 xe = rreg(mmGRPH_X_END + o) & 0x7FFF, ye = rreg(mmGRPH_Y_END + o) & 0x7FFF;
    u32 ox = rreg(mmGRPH_SURFACE_OFFSET_X + o) & 0x7FFF, oy = rreg(mmGRPH_SURFACE_OFFSET_Y + o) & 0x7FFF;
    u32 bytes = 1u << (ctl & 3), f0;
    u64 mc, phys, size, bg, fg, frame;
    int bpp;
    volatile u8 *fb;

    puts_("== crtc");
    putdec(i);
    puts_("\n");
    f0 = rreg(mmCRTC_STATUS_FRAME_COUNT + o);
    delay_ms(100);
    kv("frames/~100ms", rreg(mmCRTC_STATUS_FRAME_COUNT + o) - f0);
    kv("depth", ctl & 3);
    kv("format", (ctl >> 8) & 7);
    kv("array_mode", (ctl & GRPH_ARRAY_MODE_MASK) >> GRPH_ARRAY_MODE_SHIFT);
    puts_("\n");
    kv("view", (u64)xs << 32 | ys);
    kv("end", (u64)xe << 32 | ye);
    kv("ofs", (u64)ox << 32 | oy);
    kv("pitch", pitch);
    puts_("\n");

    mc = (u64)(rreg(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH + o) & 0xFF) << 32 |
         (rreg(mmGRPH_PRIMARY_SURFACE_ADDRESS + o) & ~0xFFu);
    phys = mc_to_phys(mc);
    size = (u64)pitch * (oy + ye) * bytes;
    kv("mc", mc);
    kv("phys", phys);
    kv("size", size);
    puts_("\n");
    if (!pitch || xe <= xs || ye <= ys || !phys || phys + size > limit) {
        puts_("surface not usable\n");
        return 0;
    }
    for (int k = 0; k < *ndone; k++)
        if (done[k] == phys) {
            puts_("same surface as an earlier CRTC (split 4K?)\n");
            return 1;
        }
    if (*ndone < MAX_DONE)
        done[(*ndone)++] = phys;
    fb = (volatile u8 *)(UC_ALIAS + phys);

    /* 1. all bytes 0xFF: white in every RGB format, whatever the tiling */
    puts_("fill white\n");
    for (u64 k = 0; k < size / 8; k++)
        ((volatile u64 *)fb)[k] = ~0UL;
    __asm__ volatile("wbinvd" ::: "memory");

    bpp = pack(ctl, 0x0040A0, &bg);
    pack(ctl, 0xFFFFFF, &fg);
    if (!bpp || opt(cmd, "nolinear", 0)) {
        puts_(bpp ? "nolinear: fill only\n" : "unknown pixel format: fill only\n");
        return 1;
    }
    wait_frames(o, 60);

    /* 2. linear surface + text + frame */
    wreg(mmGRPH_CONTROL + o, (ctl & ~GRPH_ARRAY_MODE_MASK) | GRPH_ARRAY_LINEAR_ALIGNED << GRPH_ARRAY_MODE_SHIFT);
    wait_frames(o, 2);
    kv("grph_ctl", rreg(mmGRPH_CONTROL + o));
    kv("update", rreg(mmGRPH_UPDATE + o));
    puts_("\n");
    pack(ctl, 0xFFFF00, &frame);
    draw_text(fb, (u64)(oy + ys) * pitch + ox + xs, pitch, xe - xs, ye - ys, bpp, bg, fg, frame);
    return 1;
}

/* QEMU only: bochs-display / std VGA (1234:1111) linear framebuffer, so the
 * drawing and on-screen log code can be checked with a screendump. */
static int bochs_test(u64 limit)
{
    for (u32 d = 0; d < 32; d++) {
        u32 id = pci_rd(0, d, 0, 0);
        if (id != 0x11111234)
            continue;
        u64 fbp = pci_rd(0, d, 0, 0x10) & ~0xFUL, regs = pci_rd(0, d, 0, 0x18) & ~0xFUL;
        u64 bg, fg, frame;
        volatile u16 *dispi = (volatile u16 *)(UC_ALIAS + regs + 0x500);
        const u32 w = 1024, h = 768;

        pci_wr(0, d, 0, 4, pci_rd(0, d, 0, 4) | 2);
        kv("bochs fb", fbp);
        kv("regs", regs);
        puts_("\n");
        if (!fbp || !regs || fbp + w * h * 4 > limit)
            return 0;
        dispi[4] = 0;                   /* disable */
        dispi[1] = (u16)w;
        dispi[2] = (u16)h;
        dispi[3] = 32;
        dispi[6] = (u16)w;              /* virt width */
        dispi[4] = 0x41;                /* enable | LFB */
        pack(2, 0x0040A0, &bg);
        pack(2, 0xFFFFFF, &fg);
        pack(2, 0xFFFF00, &frame);
        draw_text((volatile u8 *)(UC_ALIAS + fbp), 0, w, w, h, 4, bg, fg, frame);
        return 1;
    }
    return 0;
}

/* 32bpp linear surface (ps4/disp or bochs): text, frame, log, colour bars. */
static __attribute__((unused)) void colour_bars(volatile u8 *fb, u32 pitch, u32 w, u32 h)
{
    static const u32 bars[8] = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00,
                                 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000 };
    u32 y0 = h * 3 / 4, y1 = h - 8;
    for (u32 y = y0; y < y1; y++)
        for (u32 x = 8; x < w - 8; x++)
            ((volatile u32 *)fb)[(u64)y * pitch + x] = 0xFF000000u | bars[(x - 8) * 8 / (w - 16)];
    /* keep the log above the bars */
    if (con.fb == fb && con.y < y0) {
        u32 rows = (y0 - 8 - con.y) / (8 * con.s);
        if (rows < con.rows)
            con.rows = rows;
    }
    __asm__ volatile("wbinvd" ::: "memory");
    con_render();
}

static __attribute__((unused)) void draw_screen(u64 phys, u32 pitch_px, u32 w, u32 h)
{
    volatile u8 *fb = (volatile u8 *)(UC_ALIAS + phys);
    con.fb = 0;     /* the log follows the newest surface */
    draw_text(fb, 0, pitch_px, w, h, 4, 0xFF0040A0, 0xFFFFFFFF, 0xFFFFFF00);
    colour_bars(fb, pitch_px, w, h);
}

static const char *gpu_name(u32 dev)
{
    switch (dev) {
    case 0x9920: return "Liverpool (fat CUH-10xx/11xx)";
    case 0x9922: return "Liverpool (fat CUH-12xx)";
    case 0x9923: return "Liverpool (slim CUH-2xxx)";
    case 0x9924: return "Gladius (Pro CUH-7xxx)";
    default:     return "unknown AMD GPU";
    }
}

static const char *sb_name(u32 id)
{
    if ((id & 0xFFFF) != 0x104D)
        return "none (not a PS4?)";
    switch (id >> 16) {
    case 0x90A1: return "Aeolia";
    case 0x90CC: return "Belize";
    case 0x90DB: return "Baikal";
    default:     return "unknown Sony";
    }
}

int hdmi_main(u8 *bp)
{
    const char *cmd = 0, *v;
    u64 limit, bar, done[MAX_DONE];
    u32 bdf, cmdreg, id, want = 6;
    int ndone = 0, active = 0, drawn = 0;

    if (bp) {
        u64 cp = *(u32 *)(bp + 0x228) | (u64)*(u32 *)(bp + 0xc8) << 32;
        if (cp && cp < 1UL << 32)
            cmd = (const char *)cp;
    }
    if (!disp_cmdline)
        disp_cmdline = cmd;
    limit = setup_paging();
    uart_init(UC_ALIAS);
    HDMI_STAGE(HDMI_ST_PAGING, limit);
    puts_("\nHDMI64 start\n");
    id = pci_rd(0, 0x14, 4, 0);
    puts_("southbridge: ");
    puts_(sb_name(id));
    kv(" id", id);
    kv("uart", uart.base);
    kv("map_limit", limit);
    puts_("\n");
    puts_("cmdline=[");
    puts_(cmd ? cmd : "");
    puts_("]\n");
    if (opt(cmd, "crtc", &v) && v && *v >= '0' && *v <= '5')
        want = (u32)(*v - '0');

    if (!find_gpu(&bdf)) {
        if ((id & 0xFFFF) != 0x104D && !opt(cmd, "fixedgpu", 0)) {
            puts_("no AMD GPU on bus 0 (QEMU?)\n");
            bochs_test(limit);
            puts_("HDMI64 done\n");
            con_render();
            return HDMI_RES_NO_GPU;
        }
        /* Seen on a Slim after kexec: GPU invisible in config space. */
        puts_("no AMD GPU on bus 0: fixed register BAR like ps4-kexec\n");
        bar = PS4_GPU_MMIO;
        goto mapped;
    }
    id = pci_rd(0, bdf >> 3, bdf & 7, 0);
    puts_("gpu: ");
    puts_(gpu_name(id >> 16));
    puts_("\n");
    for (u32 r = 0x10; r <= 0x24; r += 4) {
        static const char *const nm[] = { "bar0", "bar1", "bar2", "bar3", "bar4", "bar5" };
        kv(nm[(r - 0x10) / 4], pci_rd(0, bdf >> 3, bdf & 7, r));
    }
    puts_("\n");
    cmdreg = pci_rd(0, bdf >> 3, bdf & 7, 4);
    if (!(cmdreg & 2))
        pci_wr(0, bdf >> 3, bdf & 7, 4, (cmdreg & 0xFFFF) | 2);
    bar = pci_rd(0, bdf >> 3, bdf & 7, 0x24) & ~0xFUL;
    if (!bar || bar + 0x40000 > limit) {
        puts_("BAR5 not usable\nHDMI64 done\n");
        return HDMI_RES_NO_BAR;
    }
mapped:
    mmio = (volatile u32 *)(UC_ALIAS + bar);
    HDMI_STAGE(HDMI_ST_GPU, bar);
    kv("gpu regs", bar);
    puts_("\n");
    if (rreg(mmMC_VM_FB_LOCATION) == 0xFFFFFFFF && rreg(mmCRTC_CONTROL) == 0xFFFFFFFF) {
        puts_("GPU registers read all ones: GPU not answering\nHDMI64 done\n");
        con_render();
        return HDMI_RES_DEAD;
    }

    for (u32 i = 0; i < 6; i++) {
        u32 o = crtc_off[i], cc = rreg(mmCRTC_CONTROL + o), ge = rreg(mmGRPH_ENABLE + o);
        puts_("crtc");
        putdec(i);
        puts_(": ");
        kv("ctl", cc);
        kv("grph_en", ge);
        kv("grph_ctl", rreg(mmGRPH_CONTROL + o));
        kv("addr", (u64)rreg(mmGRPH_PRIMARY_SURFACE_ADDRESS_HIGH + o) << 32 | rreg(mmGRPH_PRIMARY_SURFACE_ADDRESS + o));
        kv("pitch", rreg(mmGRPH_PITCH + o));
        kv("x_end", rreg(mmGRPH_X_END + o));
        kv("y_end", rreg(mmGRPH_Y_END + o));
        puts_("\n");
    }
    for (u32 i = 0; i < 6; i++) {
        u32 o = crtc_off[i];
        active += (rreg(mmCRTC_CONTROL + o) & 1) && (rreg(mmGRPH_ENABLE + o) & 1);
    }
    HDMI_STAGE(HDMI_ST_CRTC, active);
    active = 0;
    for (u32 i = 0; i < 6; i++) {
        u32 o = crtc_off[i];
        if (want != 6 ? i != want :
            !((rreg(mmCRTC_CONTROL + o) & 1) && (rreg(mmGRPH_ENABLE + o) & 1)))
            continue;
        active++;
        drawn += draw_crtc(i, cmd, limit, done, &ndone);
    }
    if (!active)
        puts_("no active CRTC: Orbis display did not survive kexec\n");
    puts_("HDMI64 done\n");
    con_render();
    return !active ? HDMI_RES_NO_CRTC : drawn ? HDMI_RES_DRAWN : HDMI_RES_UNUSABLE;
}