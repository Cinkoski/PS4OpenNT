/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * uart-test.c - all-in-one PS4 test payload for ps4-kexec (bzImage) that
 * reports only over the UART (PS4 -> PC; PS4: Baikal mmio32 0xC890E000
 * 115200 8N1 as Orbis left it, QEMU: COM1). Nothing waits for input.
 *
 *   PART 1  PCI (CF8 and ECAM) and GPU registers      (as ../diag)
 *   PART 2  DP->HDMI bridge over ICC-i2c, read only   (as ../bridge-test)
 *   PART 3  display bring-up (as ../disp-test), by default only "base"
 *           (works on the PS4 Slim; the DP link status read through the
 *           bridge stays 0 there, so a failed link check is only a WARN:
 *           "obraz niezweryfikowany programowo"). The picture is left on
 *           screen: full-screen colour bars + "LiberNT PS4 HDMI OK" + mode.
 *           With variants=... a list is tried, one full STAGE log each;
 *           a variant whose link the sink confirms ends the sweep
 *           ("sweepall" runs all), otherwise the first variant with the
 *           bridge up (or else the first that trained the link) is rerun
 *           at the end and left running.
 *   then    SUMMARY with a table variant -> result, repeated every 10 s.
 *
 * Every part and every display stage runs under a LAPIC watchdog
 * ("stagetimeout=" ms per stage, default 60000, 0 = off); a CPU exception
 * or a watchdog timeout prints a full register dump and continues with
 * the next part / variant.
 *
 * Command line (bootargs.txt), all ps4/disp options apply to every variant:
 *   variants=V1;V2;...  variants to try, options inside one variant
 *                       separated by ',', "base" = no extra options, e.g.
 *                       variants=base;asicinit,rate=270000;lanes=2
 *   sweepall            do not stop at the first variant that works
 *   hold=MS             sweep only: pause after every variant whose bridge
 *                       came up, time for the TV to sync (10000)
 *   stagetimeout=MS     watchdog per stage
 *   noshell             ignore the UART receiver
 *   testfault/testhang  (as a variant) ud2 / endless loop, for QEMU tests
 * If a byte arrives on the UART receiver (QEMU; the PS4 RX line does not
 * work) a small shell starts, type "help".
 */
#include "../hdmi/hdmi.c"
#include "../disp/icc.h"
#include "../disp/idt.h"
#include "../disp/disp.h"
#include "../common/checks.h"

/* PS4 Slim CUH-2216A: "base" gives the picture (the DPCD link status read
 * through the bridge does not show it, see disp.c soft_link); a sweep
 * example is in bootargs-sweep.txt. */
static const char default_variants[] = "base";

#define MAXV 32
enum { V_NOTRUN, V_DONE, V_FAULT, V_TIMEOUT };

struct var {
    char opts[80];
    int state, r, stage, err, bridge, unverified;
    u64 vec, rip, ms;
    struct disp_fb fb;
};

static struct var vars[MAXV];
static int nvar, winner = -1, shown = -1, sweepall, wd_on, icc_reinit;
static u64 hold_ms = 10000;
static const char *bootcmd;
static char optbuf[1200];

/* ------------------------------------------------------ fault recovery ---- */

static unsigned long jb[8];
static volatile int recover;    /* payload_fault() may d_longjmp(jb) */
static const char *ctx = "startup";
static u64 fault_vec, fault_rip;
static int fault_stage;
static char fault_buf[96];

void payload_fault(u64 *f, u64 *r)
{
    static int in_fault;

    wd_disarm();
    if (in_fault)       /* fault while handling a fault */
        for (;;)
            __asm__ volatile("cli; hlt");
    in_fault = 1;
    disp_stage_hook = 0;
    uart_fault("UTEST", f, r);
    con_render();
    if (icc.busy) {     /* stopped inside an ICC command: restart ICC first */
        icc.busy = 0;
        icc.ok = 0;
        icc_reinit = 1;
    }
    if (recover) {
        recover = 0;
        fault_vec = f[0];
        fault_rip = f[2];
        fault_stage = dr_last_stage;
        dprintf("UTEST %s during %s: recovering, going on with the next step\n",
                f[0] == WD_VECTOR ? "TIMEOUT (watchdog)" : "CPU EXCEPTION", ctx);
        in_fault = 0;
        d_longjmp(jb, 1);
    }
    rep_check("EXCEPTION", 0, "vector %lu at RIP %#lx during %s", f[0], f[2], ctx);
    rep_idle("stopped after a CPU exception", 0);
}

static const char *fault_desc(void)
{
    if (fault_vec == WD_VECTOR)
        d_snprintf(fault_buf, sizeof(fault_buf), "TIMEOUT: watchdog, no progress for %lu ms", dr_stage_ms);
    else
        d_snprintf(fault_buf, sizeof(fault_buf), "EXCEPTION %lu at RIP %#lx", fault_vec, fault_rip);
    return fault_buf;
}

/* Runs fn under the watchdog (ms, 0 = fn arms it itself); -1 after a fault. */
static int guard(const char *what, u64 ms, void (*fn)(void))
{
    ctx = what;
    if (d_setjmp(jb)) {
        wd_disarm();
        disp_cmdline = bootcmd;
        if (icc_reinit && icc.found) {
            icc_reinit = 0;
            icc_init(disp_map_limit, UC_ALIAS);
            dprintf("ICC re-initialised after the fault: %s\n", icc.ok ? "OK" : "FAIL");
        }
        return -1;
    }
    recover = 1;
    if (ms && wd_on)
        wd_arm(ms);
    fn();
    wd_disarm();
    recover = 0;
    return 0;
}

/* ------------------------------------------------------------ variants ---- */

static void parse_variants(const char *s)
{
    nvar = 0;
    while (s && *s && *s != ' ' && nvar < MAXV) {
        struct var *v = &vars[nvar];
        u32 n = 0;
        while (*s && *s != ' ' && *s != ';') {
            if (n < sizeof(v->opts) - 1)
                v->opts[n++] = *s;
            s++;
        }
        v->opts[n] = 0;
        if (*s == ';')
            s++;
        if (n)
            nvar++;
    }
}

/* Stage reached when a variant faulted: the one after the last reported. */
static const char *where(int s)
{
    static char b[48];

    if (!s)
        return "before stage 1 GPU";
    d_snprintf(b, sizeof(b), "in stage %d %s (after %d %s)", s + 1, dr_stage_name(s + 1), s, dr_stage_name(s));
    return b;
}

static const char *vres(const struct var *v)
{
    static char b[160];
    u32 n = 0;

    switch (v->state) {
    case V_NOTRUN:
        return "not run (sweep stopped at the working variant)";
    case V_FAULT:
        n = d_snprintf(b, sizeof(b), "EXCEPTION %lu at RIP %#lx %s", v->vec, v->rip, where(v->stage));
        break;
    case V_TIMEOUT:
        n = d_snprintf(b, sizeof(b), "TIMEOUT (hang) %s", where(v->stage));
        break;
    default:
        if (v->r)
            n = d_snprintf(b, sizeof(b), "FAIL at stage %d %s, err %d", v->stage, dr_stage_name(v->stage), v->err);
        else if (v->bridge && v->unverified)
            n = d_snprintf(b, sizeof(b), "OK (obraz niezweryfikowany programowo): bridge up, link WARN, %ux%u",
                           v->fb.width, v->fb.height);
        else if (v->bridge)
            n = d_snprintf(b, sizeof(b), "OK: link + bridge up, %ux%u", v->fb.width, v->fb.height);
        else
            n = d_snprintf(b, sizeof(b), "link OK, bridge NOT set up (no HDMI picture expected)");
        if (!v->r && v->stage)
            n += d_snprintf(b + n, sizeof(b) - n, "; stage %d %s err %d", v->stage, dr_stage_name(v->stage),
                            v->err);
        break;
    }
    d_snprintf(b + n, sizeof(b) - n, " [%lu ms]", v->ms);
    return b;
}

static struct var *rv;

static void do_variant(void)
{
    disp_cmdline = optbuf;
    if (d_opt("testfault", 0)) {
        dlog("testfault: ud2\n");
        __asm__ volatile("ud2");
    }
    if (d_opt("testhang", 0)) {
        if (!dr_stage_ms) {
            dlog("testhang: no watchdog, not hanging\n");
            return;
        }
        dlog("testhang: endless loop\n");
        wd_arm(dr_stage_ms);
        for (;;)
            __asm__ volatile("pause");
    }
    rv->r = disp_run(optbuf, &rv->fb);
}

static void run_variant(struct var *v, int i)
{
    const char *o = rep_streq(v->opts, "base") ? "" : v->opts;
    u64 t0;

    d_snprintf(optbuf, sizeof(optbuf), "%s %s", o, bootcmd ? bootcmd : "");
    for (u32 k = 0; o[k]; k++)
        if (optbuf[k] == ',')
            optbuf[k] = ' ';
    dlog("\n");
    if (i < nvar)
        dprintf("===== VARIANT %d/%d: %s =====\n", i + 1, nvar, v->opts);
    else
        dprintf("===== shell disp: %s =====\n", v->opts);
    d_memset(&v->fb, 0, sizeof(v->fb));
    v->r = -100;
    v->stage = v->err = v->bridge = v->unverified = 0;
    dr_last_stage = 0;
    rv = v;
    t0 = uart_ms();
    if (guard("display variant", 0, do_variant)) {
        v->state = fault_vec == WD_VECTOR ? V_TIMEOUT : V_FAULT;
        v->vec = fault_vec;
        v->rip = fault_rip;
        v->stage = fault_stage;
    } else {
        v->state = V_DONE;
        v->stage = dr_first_stage;
        v->err = dr_first_err;
        v->bridge = dr_bridge_ok;
        v->unverified = dr_unverified;
    }
    v->ms = uart_ms() - t0;
    disp_cmdline = bootcmd;
    if (i < nvar)
        dprintf("VARIANT %d/%d [%s] RESULT: %s\n", i + 1, nvar, v->opts, vres(v));
    else
        dprintf("shell disp [%s] RESULT: %s\n", v->opts, vres(v));
    con_render();
}

/* Big text box (font8x8 scaled by s) centred horizontally at row y0. */
static u32 banner_h;

static u32 banner_line(volatile u32 *p, u32 pitch, u32 w, u32 y0, u32 s, const char *t, u32 fg)
{
    u32 n = 0, x0;

    while (t[n])
        n++;
    if (!s || n * 8 * s + 4 * s > w)
        s = w / (n * 8 + 4) ? w / (n * 8 + 4) : 1;
    x0 = n * 8 * s + 4 * s < w ? (w - n * 8 * s - 4 * s) / 2 : 0;
    for (u32 y = 0; y < 12 * s && y0 + y < banner_h; y++)
        for (u32 x = 0; x < n * 8 * s + 4 * s && x0 + x < w; x++) {
            u32 gx = x >= 2 * s ? (x - 2 * s) / s : ~0u, gy = y >= 2 * s ? (y - 2 * s) / s : ~0u;
            int on = gx < n * 8 && gy < 8 && glyph_px(t[gx / 8], gx % 8, gy);
            p[(u64)(y0 + y) * pitch + x0 + x] = on ? fg : 0xFF000000u;
        }
    return y0 + 12 * s;
}

/* Full-screen colour bars (as disp.c draws them) with a big caption; the
 * on-screen log is not drawn on this surface so it stays as it is. */
static int show(const struct var *v)
{
    static const u32 bars[8] = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00,
                                 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000 };
    const struct disp_fb *fb = &v->fb;
    volatile u32 *p;
    u32 pitch, w, h, s, y;
    char l2[96];

    if (!fb->phys || !fb->width || !fb->height || fb->width < 64 || fb->height < 64 ||
        fb->phys + (u64)fb->pitch * fb->height > disp_map_limit)
        return 0;
    p = (volatile u32 *)(UC_ALIAS + fb->phys);
    pitch = fb->pitch / 4;
    w = fb->width;
    h = fb->height;
    banner_h = h;
    if (con.fb == (volatile u8 *)p)
        con.fb = 0;
    for (y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++)
            p[(u64)y * pitch + x] = 0xFF000000u | bars[x * 8 / w];
    s = (w * 3 / 4) / (19 * 8);
    if (s > h / 48)
        s = h / 48;
    if (!s)
        s = 1;
    y = banner_line(p, pitch, w, h / 3, s, "LiberNT PS4 HDMI OK", 0xFFFFFFFFu);
    d_snprintf(l2, sizeof(l2), "%ux%u  variant: %s", w, h, v->opts);
    y = banner_line(p, pitch, w, y + s, s / 2, l2, 0xFFFFFF00u);
    if (v->unverified && y + 12 * (s / 3 + 1) < h)
        banner_line(p, pitch, w, y + s, s / 3, "link not verified by software - UART log every 10 s", 0xFF00FFFFu);
    __asm__ volatile("wbinvd" ::: "memory");
    dprintf("SCREEN: colour bars + caption \"LiberNT PS4 HDMI OK\" / \"%s\" drawn at %#lx\n", l2, fb->phys);
    return 1;
}

static void sweep(void)
{
    int partial = -1, cand = -1, i, last, pick;

    winner = shown = -1;
    for (i = 0; i < nvar; i++)
        vars[i].state = V_NOTRUN;
    dlog("\n");
    dprintf("===== PART 3: display bring-up, %d variants%s =====\n", nvar, sweepall ? " (sweepall)" : "");
    for (i = 0; i < nvar; i++) {
        struct var *v = &vars[i];
        run_variant(v, i);
        if (nvar > 1 && v->state == V_DONE && v->bridge && hold_ms) {
            dprintf("VARIANT %d [%s]: bridge is up, holding %lu ms - colour bars on the TV now = this variant works\n",
                    i + 1, v->opts, hold_ms);
            d_mdelay((u32)hold_ms);
        }
        if (v->state != V_DONE || v->r)
            continue;
        if (v->bridge && !v->unverified && winner < 0) {
            winner = i;
            dprintf("VARIANT %d [%s] brings the display up (link verified)%s\n", i + 1, v->opts,
                    sweepall || i == nvar - 1 ? "" : ", sweep stopped");
            if (!sweepall)
                break;
        } else if (v->bridge && v->unverified && cand < 0) {
            cand = i;
        } else if (!v->bridge && partial < 0) {
            partial = i;
        }
    }
    last = i < nvar ? i : nvar - 1;
    pick = winner >= 0 ? winner : cand >= 0 ? cand : partial;
    i = pick;
    if (i >= 0 && i != last) {
        static struct var again;
        again = vars[i];
        dlog("\n");
        dprintf("===== rerunning VARIANT %d [%s] to leave it running =====\n", i + 1, again.opts);
        run_variant(&again, i);
        shown = again.state == V_DONE && !again.r && show(&again) ? i : -1;
    } else if (i >= 0) {
        shown = show(&vars[i]) ? i : -1;
    }
    if (winner >= 0)
        rep_check("DISPLAY", 1, "variant %d [%s] trained the link and set up the bridge: picture expected",
                  winner + 1, vars[winner].opts);
    else if (cand >= 0)
        rep_check("DISPLAY", REP_WARN, "variant %d [%s]: bridge up, DP link not confirmed by DPCD - picture "
                  "expected but NOT verified by software (obraz niezweryfikowany programowo)",
                  cand + 1, vars[cand].opts);
    else if (partial >= 0)
        rep_check("DISPLAY", 0, "no variant set up the bridge; variant %d [%s] trained the link (left running)",
                  partial + 1, vars[partial].opts);
    else
        rep_check("DISPLAY", 0, "no variant brought the display up");
}

static void variant_table(void)
{
    int run = 0, ok = 0, unv = 0, fail = 0, exc = 0, tmo = 0;

    for (int i = 0; i < nvar; i++) {
        const struct var *v = &vars[i];
        run += v->state != V_NOTRUN;
        ok += v->state == V_DONE && !v->r && v->bridge;
        unv += v->state == V_DONE && !v->r && v->bridge && v->unverified;
        fail += v->state == V_DONE && (v->r || !v->bridge);
        exc += v->state == V_FAULT;
        tmo += v->state == V_TIMEOUT;
    }
    dprintf("  VARIANTS (PODSUMOWANIE): %d of %d run, %d OK (%d not verified by software), %d FAIL, "
            "%d EXCEPTION, %d TIMEOUT\n", run, nvar, ok, unv, fail, exc, tmo);
    for (int i = 0; i < nvar; i++)
        dprintf("   %2d %c %-36s %s\n", i + 1, i == shown ? '*' : ' ', vars[i].opts, vres(&vars[i]));
    if (shown >= 0)
        dprintf("  * = left on screen: variant %d [%s]\n", shown + 1, vars[shown].opts);
    else
        dlog("  nothing left on screen\n");
}

/* --------------------------------------------------------------- parts ---- */

static void part_pci(void)
{
    dlog("\n");
    dlog("===== PART 1: PCI and GPU registers =====\n");
    chk_pci(1);
    chk_gpu();
}

static void part_bridge(void)
{
    dlog("\n");
    dlog("===== PART 2: HDMI bridge (ICC-i2c, read only) =====\n");
    chk_bridge();
}

/* ------------------------------------------- shell (only if RX works) ---- */

static const char *skip(const char *p)
{
    while (*p == ' ')
        p++;
    return p;
}

static int num(const char **pp, u64 *v)
{
    const char *p = skip(*pp);
    u64 x = 0;
    int base = 10, n = 0;

    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        base = 16;
        p += 2;
    }
    for (;; p++, n++) {
        int c = *p, d;
        if (c >= '0' && c <= '9')
            d = c - '0';
        else if (base == 16 && (c | 32) >= 'a' && (c | 32) <= 'f')
            d = (c | 32) - 'a' + 10;
        else
            break;
        x = x * base + d;
    }
    if (!n || (*p && *p != ' '))
        return 0;
    *v = x;
    *pp = p;
    return 1;
}

static int word(const char **pp, const char *w)
{
    const char *p = skip(*pp);

    while (*w && *p == *w)
        p++, w++;
    if (*w || (*p && *p != ' '))
        return 0;
    *pp = p;
    return 1;
}

static const char *sh_args;

static void sh_help(void)
{
    dlog("commands (numbers: decimal or 0x hex):\n"
         "  help                 this list\n"
         "  pci [bus]            scan a bus via CF8 and ECAM\n"
         "  cfg b d f [reg]      config space dump (CF8 and ECAM) or one register\n"
         "  rd phys [count]      read 32-bit MMIO (UC), up to 256 dwords\n"
         "  wr phys val          write 32-bit MMIO\n"
         "  gpu                  GPU BAR, MC_VM_FB_LOCATION, CRTCs\n"
         "  bridge               bridge detect + register dump\n"
         "  i2c rd reg | i2c wr reg val   bridge register over ICC-i2c\n"
         "  disp [options]       display bring-up with these options\n"
         "  sweep                run all variants again\n"
         "  opts                 command line and variant list\n"
         "  summary              print the SUMMARY\n"
         "  reboot | halt\n");
}

static void sh_pci(void)
{
    u64 bus = 0;

    if (*skip(sh_args) && (!num(&sh_args, &bus) || bus > 255)) {
        dlog("usage: pci [bus 0-255]\n");
        return;
    }
    dprintf("bus %lu via CF8: %d functions\n", bus, chk_pci_scan((u32)bus, 0));
    dprintf("bus %lu via ECAM: %d functions\n", bus, chk_pci_scan((u32)bus, 1));
}

static void sh_cfg(void)
{
    u64 b, d, f, r;

    if (!num(&sh_args, &b) || !num(&sh_args, &d) || !num(&sh_args, &f) || b > 255 || d > 31 || f > 7) {
        dlog("usage: cfg bus dev fn [reg]\n");
        return;
    }
    if (num(&sh_args, &r)) {
        r &= 0xFFC;
        dprintf("%02lx:%02lx.%lu [%03lx] CF8=%08x ECAM=%08x\n", b, d, f, r,
                r < 0x100 ? chk_cfg_rd(0, b, d, f, r) : 0xFFFFFFFF, chk_cfg_rd(1, b, d, f, r));
        return;
    }
    for (int e = 0; e < 2; e++)
        for (u32 o = 0; o < 0x100; o += 16)
            dprintf("%s %02lx:%02lx.%lu %02x: %08x %08x %08x %08x\n", e ? "ECAM" : "CF8 ", b, d, f, o,
                    chk_cfg_rd(e, b, d, f, o), chk_cfg_rd(e, b, d, f, o + 4), chk_cfg_rd(e, b, d, f, o + 8),
                    chk_cfg_rd(e, b, d, f, o + 12));
}

static int mmio_ok(u64 a, u64 n)
{
    if (a + n * 4 > disp_map_limit || a + n * 4 < a) {
        dprintf("address %#lx not mapped (limit %#lx)\n", a, disp_map_limit);
        return 0;
    }
    return 1;
}

static void sh_rd(void)
{
    u64 a, n = 1;

    if (!num(&sh_args, &a) || (*skip(sh_args) && !num(&sh_args, &n)) || !n || n > 256) {
        dlog("usage: rd phys [count 1-256]\n");
        return;
    }
    a &= ~3UL;
    if (!mmio_ok(a, n))
        return;
    for (u64 i = 0; i < n; i += 4) {
        char b[64];
        u32 o = 0;
        for (u64 k = i; k < n && k < i + 4; k++)
            o += d_snprintf(b + o, sizeof(b) - o, " %08x", *(volatile u32 *)(UC_ALIAS + a + k * 4));
        dprintf("%010lx:%s\n", a + i * 4, b);
    }
}

static void sh_wr(void)
{
    u64 a, v;

    if (!num(&sh_args, &a) || !num(&sh_args, &v) || v > 0xFFFFFFFFUL) {
        dlog("usage: wr phys val\n");
        return;
    }
    a &= ~3UL;
    if (!mmio_ok(a, 1))
        return;
    *(volatile u32 *)(UC_ALIAS + a) = (u32)v;
    dprintf("%010lx <- %08lx, reads back %08x\n", a, v, *(volatile u32 *)(UC_ALIAS + a));
}

static void sh_gpu(void)
{
    chk_gpu();
}

static void sh_bridge(void)
{
    chk_bridge();
}

static void sh_i2c(void)
{
    u64 reg, v;
    u8 b;
    int r;

    if (word(&sh_args, "rd") && num(&sh_args, &reg) && reg <= 0xFFFF) {
        r = chk_bridge_rd((u16)reg, &b);
        if (r)
            dprintf("bridge %#06lx: error %d\n", reg, r);
        else
            dprintf("bridge %#06lx = %#04x\n", reg, b);
    } else if (word(&sh_args, "wr") && num(&sh_args, &reg) && num(&sh_args, &v) && reg <= 0xFFFF && v <= 0xFF) {
        r = chk_bridge_wr((u16)reg, (u8)v);
        dprintf("bridge %#06lx <- %#04lx: %s %d\n", reg, v, r < 0 ? "error" : "ok", r);
    } else {
        dlog("usage: i2c rd reg | i2c wr reg val\n");
    }
}

static void sh_disp(void)
{
    static struct var v;
    int i;

    d_memset(&v, 0, sizeof(v));
    d_snprintf(v.opts, sizeof(v.opts), "%s", *skip(sh_args) ? skip(sh_args) : "base");
    for (i = 0; v.opts[i]; i++)
        if (v.opts[i] == ' ')
            v.opts[i] = ',';
    run_variant(&v, nvar);
    if (v.state == V_DONE && !v.r && show(&v))
        dlog("surface drawn\n");
}

static void sh_opts(void)
{
    dprintf("cmdline=[%s]\n", bootcmd ? bootcmd : "");
    for (int i = 0; i < nvar; i++)
        dprintf("  variant %2d: %s\n", i + 1, vars[i].opts);
}

static void sh_reboot(void)
{
    dlog("SHELL reboot: 0xCF9, keyboard controller, triple fault\n");
    d_outb(0xCF9, 0x02);
    d_mdelay(10);
    d_outb(0xCF9, 0x06);
    d_mdelay(500);
    d_outb(0x64, 0xFE);
    d_mdelay(500);
    {
        static const struct __attribute__((packed)) { u16 lim; u64 base; } none = { 0, 0 };
        __asm__ volatile("lidt %0; int3" :: "m"(none));
    }
}

static const struct {
    const char *name;
    void (*fn)(void);
} cmds[] = {
    { "help", sh_help }, { "pci", sh_pci }, { "cfg", sh_cfg }, { "rd", sh_rd }, { "wr", sh_wr },
    { "gpu", sh_gpu }, { "bridge", sh_bridge }, { "i2c", sh_i2c }, { "disp", sh_disp },
    { "sweep", sweep }, { "opts", sh_opts }, { "summary", rep_summary }, { "reboot", sh_reboot },
};

static void sh_exec(const char *l)
{
    if (word(&l, "halt")) {
        dlog("SHELL halt\n");
        for (;;)
            __asm__ volatile("cli; hlt");
    }
    for (u32 i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++)
        if (word(&l, cmds[i].name)) {
            sh_args = l;
            if (cmds[i].fn == sweep || cmds[i].fn == sh_disp)
                cmds[i].fn();   /* guarded per variant inside */
            else if (guard("shell command", 30000, cmds[i].fn))
                dprintf("command aborted: %s\n", fault_desc());
            return;
        }
    dprintf("unknown command '%s', try help\n", l);
}

static char line[160];
static u32 llen;
static int shell_on;

static int shell_poll(void)
{
    int c, any = 0;

    while ((c = uart_getc()) >= 0) {
        any = 1;
        if (!shell_on) {
            shell_on = 1;
            uart_puts("\nSHELL: input on the UART, type 'help'\nps4> ");
            if (c == '\r' || c == '\n')
                continue;
        }
        if (c == '\r' || c == '\n') {
            uart_puts("\n");
            line[llen] = 0;
            if (llen)
                sh_exec(line);
            llen = 0;
            uart_puts("ps4> ");
        } else if (c == 8 || c == 127) {
            if (llen) {
                llen--;
                uart_puts("\b \b");
            }
        } else if (c >= 32 && c < 127 && llen < sizeof(line) - 1) {
            line[llen++] = (char)c;
            uart_putc((char)c);
        }
    }
    return any;
}

/* ---------------------------------------------------------------- main ---- */

static u32 fake_icc[2][1024] __attribute__((aligned(4096)));

void uarttest_main(u8 *bp)
{
    const char *v;
    int deferred = 0;
    u64 limit, n;

    bootcmd = rep_cmdline(bp);
    disp_cmdline = bootcmd;
    disp_boot_params = bp;
    uart_init(0);
    disp_log_hook = puts_;
    idt_init();
    rep_init("UTEST");
    dlog("\n");
    dprintf("UTEST start: PS4 UART test payload, UART %s at %#lx (PCI 0:20.4 %08x)\n", uart.kind, uart.base,
            uart.sbid);
    dprintf("cmdline=[%s]\n", bootcmd ? bootcmd : "");
    if (d_opt("icctest", 0)) {
        dlog("icctest: ICC in RAM, expect timeouts\n");
        icc.found = 1;
        icc.regs = (u64)fake_icc[0];
        icc.spm = (u64)fake_icc[1];
        fake_icc[1][BUF_EMPTY / 4] = 1;
    }
    /* kexec maps 0-4 GiB: talk to the EMC before touching anything else. */
    if (!icc_init(1UL << 32, 0) && icc.found && !icc.fails)
        deferred = 1;

    limit = setup_paging();
    disp_va = UC_ALIAS;
    disp_map_limit = limit;
    uart_init(UC_ALIAS);
    rep_check("PAGING", 1, "WB identity + UC alias at %#lx, %lu GiB mapped", UC_ALIAS, limit >> 30);
    if (icc.ok)
        icc.va = UC_ALIAS;
    else if (deferred)
        icc_init(limit, UC_ALIAS);
    rep_check("ICC", icc.ok, "%s, regs %#lx spm %#lx, fails %d", icc.found ? "mailbox found" : "no mailbox",
              icc.regs, icc.spm, icc.fails);
    dr_stage_ms = d_opt_num("stagetimeout", &n) ? n : 60000;
    wd_on = dr_stage_ms && wd_init(UC_ALIAS);
    if (!wd_on)
        dr_stage_ms = 0;
    rep_check("WATCHDOG", wd_on ? REP_INFO : 0, "%s, %lu ms per stage, LAPIC %lu ticks/ms",
              wd_on ? "on" : "OFF (hangs cannot be caught)", dr_stage_ms, wd_ticks_ms);
    sweepall = d_opt("sweepall", 0);
    d_opt_num("hold", &hold_ms);
    parse_variants(d_opt("variants", &v) && v && *v && *v != ' ' ? v : default_variants);
    if (!nvar)
        parse_variants(default_variants);
    dprintf("%d display variants:", nvar);
    for (int i = 0; i < nvar; i++)
        dprintf(" %d=[%s]", i + 1, vars[i].opts);
    dlog("\n");

    if (guard("PART 1 (PCI/GPU)", 120000, part_pci))
        rep_check("PART1-CRASH", 0, "%s", fault_desc());
    if (guard("PART 2 (bridge)", 120000, part_bridge))
        rep_check("PART2-CRASH", 0, "%s", fault_desc());
    sweep();
    if (shown < 0 && bochs_test(limit))         /* QEMU: show the log anyway */
        colour_bars(con.fb, 1024, 1024, 768);
    con_render();
    rep_extra = variant_table;
    rep_idle(winner >= 0 ? "done: display up" : shown >= 0 && vars[shown].unverified ?
             "done: display up (obraz niezweryfikowany programowo - check the TV)" : "done: display NOT up",
             d_opt("noshell", 0) ? 0 : shell_poll);
}
