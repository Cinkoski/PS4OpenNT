/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * diag.c - PS4 diagnostic payload for ps4-kexec (bzImage), text over UART.
 *
 * Everything goes to the UART (PS4: Baikal mmio32 0xC890E000, 115200 8N1 as
 * Orbis left it; QEMU: COM1) with millisecond timestamps, see
 * ../disp/uart.c, and to the screen log when a surface can be drawn:
 *   CHECK PAGING        own page tables (WB identity + UC alias)
 *   CHECK ICC           southbridge ICC (EMC) mailbox answers
 *   CHECK PCI-CF8/-ECAM bus 0 through CF8/CFC and ECAM 0xF8000000
 *   CHECK GPU-PCI       0:1.0 is the AMD GPU (CF8 or ECAM)
 *   CHECK GPU-BAR/-REGS register BAR (PCI BAR5, gpubase= or fixed
 *                       0xE4800000) and whether it answers
 *   CHECK FB-LOCATION   MC_VM_FB_LOCATION / FB_OFFSET / AGP aperture
 *   CHECK CRTC          CRTCs Orbis left running
 *   CHECK ORBIS-SCANOUT ../hdmi drawing into the surface Orbis left
 * then a SUMMARY block, repeated every 10 s. A CPU exception prints a full
 * register dump and the summary.
 *
 * Command line (testing): "icctest" points ICC at RAM (exercises the
 * timeouts under QEMU), "fault" executes ud2 at the end.
 */
#include "../hdmi/hdmi.c"
#include "../disp/icc.h"
#include "../disp/idt.h"
#include "../common/checks.h"

static const char *const hres_name[] = {
    "?", "no GPU found", "GPU BAR not usable", "no active CRTC (Orbis display gone)",
    "active CRTC but surface unusable", "picture drawn into the Orbis surface",
    "GPU registers read all ones",
};

void payload_fault(u64 *f, u64 *r)
{
    static int depth;

    wd_disarm();
    if (++depth > 1)
        for (;;)
            __asm__ volatile("cli; hlt");
    uart_fault("DIAG", f, r);
    con_render();
    if (icc.busy) {     /* faulted inside ICC itself: do not touch it again */
        icc.busy = 0;
        icc.ok = 0;
    }
    rep_check("EXCEPTION", 0, "vector %lu at RIP %#lx, CR2 see dump", f[0], f[2]);
    rep_idle("stopped after a CPU exception", 0);
}

static u32 fake_icc[2][1024] __attribute__((aligned(4096)));

void diag_main(u8 *bp)
{
    const char *cmd = rep_cmdline(bp);
    int res, deferred = 0;
    u64 limit;

    disp_cmdline = cmd;
    uart_init(0);
    disp_log_hook = puts_;
    idt_init();
    rep_init("DIAG");
    dlog("\n");
    dprintf("DIAG start: UART %s at %#lx (PCI 0:20.4 %08x)\n", uart.kind, uart.base, uart.sbid);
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
    rep_check("PAGING", 1, "WB identity + UC alias at %#lx, %lu GiB mapped", UC_ALIAS, limit >> 30);
    if (icc.ok)
        icc.va = UC_ALIAS;
    else if (deferred)
        icc_init(limit, UC_ALIAS);
    rep_check("ICC", icc.ok, "%s, regs %#lx spm %#lx, fails %d", icc.found ? "mailbox found" : "no mailbox",
              icc.regs, icc.spm, icc.fails);

    chk_pci(1);
    chk_gpu();

    dlog("--- drawing into the Orbis scanout (ps4/hdmi) ---\n");
    res = hdmi_main(bp);
    rep_check("ORBIS-SCANOUT", res == HDMI_RES_DRAWN ? 1 : REP_INFO, "%s",
              res > 0 && res <= HDMI_RES_DEAD ? hres_name[res] : "?");
    con_render();
    if (d_opt("fault", 0)) {
        dlog("fault: ud2\n");
        __asm__ volatile("ud2");
    }
    rep_idle("done", 0);
}
