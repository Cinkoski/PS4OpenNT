/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * disp-test.c - PS4 display bring-up test for ps4-kexec (bzImage payload).
 *
 * Runs disp_init() (ps4/disp: Liverpool DCE8 + DP link + DP->HDMI bridge),
 * then draws "HELLO PS4!", colour bars and the on-screen log into the new
 * 32bpp linear framebuffer. Every stage is printed as plain text on the
 * UART (PS4: Baikal mmio32 0xC890E000, QEMU: COM1), see ../disp/uart.c:
 *   STAGE n NAME: OK|FAIL (err; registers / parameters of that stage)
 *     1 GPU, 2 VBIOS, 3 ATOM, 4 HWINIT, 5 DPCD, 6 CRTC, 7 LINK, 8 BRIDGE,
 *     9 DONE
 * followed by a SUMMARY block repeated every 10 s. Each stage has a
 * watchdog ("stagetimeout=" ms, default 60000, 0 = off): a hang or a CPU
 * exception prints a full register dump and the summary.
 *
 * Command line: all ps4/disp options (README.txt), plus "icctest" (ICC in
 * RAM, exercises timeouts), "fault" (ud2 at the end), "nofallback" (no
 * second attempt at 720p).
 */
#include "../hdmi/hdmi.c"
#include "../disp/icc.h"
#include "../disp/idt.h"
#include "../disp/disp.h"
#include "../common/checks.h"

void payload_fault(u64 *f, u64 *r)
{
    static int depth;

    wd_disarm();
    if (++depth > 1)
        for (;;)
            __asm__ volatile("cli; hlt");
    uart_fault("DISPTEST", f, r);
    con_render();
    if (icc.busy) {
        icc.busy = 0;
        icc.ok = 0;
    }
    if (f[0] == WD_VECTOR)
        rep_check("DISP", 0, "TIMEOUT in stage after %s (no progress for %lu ms)",
                  dr_stage_name(dr_last_stage), dr_stage_ms);
    else
        rep_check("EXCEPTION", 0, "vector %lu at RIP %#lx", f[0], f[2]);
    rep_idle("stopped after a CPU exception", 0);
}

static void stage_cb(int s, int err)
{
    (void)s;
    (void)err;
    con_render();
}

static u32 fake_icc[2][1024] __attribute__((aligned(4096)));
static char cmd720[1024];

void disptest_main(u8 *bp)
{
    const char *cmd = rep_cmdline(bp);
    int deferred = 0, r;
    u64 limit, v;
    struct disp_fb fb;

    disp_cmdline = cmd;
    uart_init(0);
    disp_log_hook = puts_;
    idt_init();
    rep_init("DISPTEST");
    dlog("\n");
    dprintf("DISPTEST start: UART %s at %#lx (PCI 0:20.4 %08x)\n", uart.kind, uart.base, uart.sbid);
    dprintf("cmdline=[%s]\n", cmd ? cmd : "");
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
    if (icc.ok)
        icc.va = UC_ALIAS;
    else if (deferred)
        icc_init(limit, UC_ALIAS);
    rep_check("ICC", icc.ok, "%s, regs %#lx spm %#lx, fails %d", icc.found ? "mailbox found" : "no mailbox",
              icc.regs, icc.spm, icc.fails);
    dr_stage_ms = d_opt_num("stagetimeout", &v) ? v : 60000;
    if (dr_stage_ms && !wd_init(UC_ALIAS)) {
        dlog("no LAPIC timer: stage watchdog off\n");
        dr_stage_ms = 0;
    }
    rep_check("WATCHDOG", REP_INFO, "%lu ms per stage%s", dr_stage_ms, dr_stage_ms ? "" : " (off)");

    disp_boot_params = bp;
    dr_stage_cb = stage_cb;
    d_memset(&fb, 0, sizeof(fb));
    r = disp_run(cmd, &fb);
    rep_check("DISP", !r, "disp_init=%d, first failed stage %d %s err %d, bridge %s", r, dr_first_stage,
              dr_stage_name(dr_first_stage), dr_first_err, dr_bridge_ok ? "OK" : "not OK");
    if ((r == -DS_LINK || r == -DS_BRIDGE) && !d_opt("mode", 0) && !d_opt("nofallback", 0)) {
        d_snprintf(cmd720, sizeof(cmd720), "%s mode=720", cmd ? cmd : "");
        dlog("DISPTEST retry at 720p\n");
        r = disp_run(cmd720, &fb);
        rep_check("DISP-720P", !r, "disp_init=%d, first failed stage %d %s err %d", r, dr_first_stage,
                  dr_stage_name(dr_first_stage), dr_first_err);
    }
    if (fb.phys && fb.width && fb.phys + (u64)fb.pitch * fb.height <= limit) {
        rep_check("FB", REP_INFO, "%ux%u pitch %u at %#lx (mc %#lx), colour bars drawn", fb.width, fb.height,
                  fb.pitch, fb.phys, fb.mc);
        draw_screen(fb.phys, fb.pitch / 4, fb.width, fb.height);
    } else if (bochs_test(limit)) {
        colour_bars(con.fb, 1024, 1024, 768);
    }
    if (d_opt("fault", 0)) {
        dlog("fault: ud2\n");
        __asm__ volatile("ud2");
    }
    if (!r && dr_unverified)
        rep_check("DISP-LINK", REP_WARN, "WARN: DP link not confirmed by DPCD - picture not verified by software");
    rep_idle(r ? "done: display NOT up" : dr_unverified ? "done: display up (picture not verified by software)" : "done: display up", 0);
}
