/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * bridge_test.c - PS4 payload for ps4-kexec that checks the ICC-tunnelled
 * I2C path to the DP->HDMI bridge without any GPU work: ICC init,
 * bridge_detect() and a few read-only bridge registers. Nothing is written
 * to the bridge. Everything is printed as plain text on the UART (PS4:
 * Baikal mmio32 0xC890E000, QEMU: COM1), see ../disp/uart.c:
 *   CHECK ICC            southbridge ICC (EMC) mailbox answers
 *   CHECK BRIDGE-DETECT  MN86471A / MN864729 / error code (bridge.h)
 *   CHECK BRIDGE-REGS    TSYSCTRL, TSRST, INFENA, VMUTECNT, AKESTA, HDCPEN
 *                        and two variant-specific registers
 * then a SUMMARY block repeated every 10 s; a CPU exception prints a full
 * register dump and the summary.
 * Options: "icctest" points ICC at RAM (exercises the timeouts in QEMU),
 * "devid=0x99xx" overrides the GPU device id used for the variant.
 */
#include "../disp/dint.h"
#include "../disp/uart.h"
#include "../disp/icc.h"
#include "../disp/idt.h"
#include "../common/checks.h"

unsigned int disp_devid;

void *memset(void *d, int c, unsigned long n)
{
    d_memset(d, c, n);
    return d;
}

void *memcpy(void *d, const void *s, unsigned long n)
{
    d_memcpy(d, s, n);
    return d;
}

void payload_fault(u64 *f, u64 *r)
{
    static int depth;

    wd_disarm();
    if (++depth > 1)
        for (;;)
            __asm__ volatile("cli; hlt");
    uart_fault("BTEST", f, r);
    if (icc.busy) {
        icc.busy = 0;
        icc.ok = 0;
    }
    rep_check("EXCEPTION", 0, "vector %lu at RIP %#lx", f[0], f[2]);
    rep_idle("stopped after a CPU exception", 0);
}

static u32 fake_icc[2][1024] __attribute__((aligned(4096)));

void bridge_test_main(u8 *bp)
{
    u64 v;

    disp_cmdline = rep_cmdline(bp);
    uart_init(0);       /* kexec identity-maps 0-4 GiB */
    disp_log_hook = uart_log;
    idt_init();
    rep_init("BTEST");
    dlog("\n");
    dprintf("BTEST start: UART %s at %#lx (PCI 0:20.4 %08x)\n", uart.kind, uart.base, uart.sbid);
    dprintf("cmdline=[%s]\n", disp_cmdline ? disp_cmdline : "");
    if (d_opt_num("devid", &v))
        disp_devid = (unsigned int)v;
    if (d_opt("icctest", 0)) {
        dlog("icctest: ICC in RAM, expect timeouts\n");
        icc.found = 1;
        icc.regs = (u64)fake_icc[0];
        icc.spm = (u64)fake_icc[1];
        fake_icc[1][BUF_EMPTY / 4] = 1;
    }
    icc_init(1UL << 32, 0);
    rep_check("ICC", icc.ok, "%s, regs %#lx spm %#lx, fails %d", icc.found ? "mailbox found" : "no mailbox",
              icc.regs, icc.spm, icc.fails);
    if (d_opt("icctest", 0)) {
        dlog("icctest: re-arming fake ICC for the bridge commands\n");
        fake_icc[1][BUF_EMPTY / 4] = 1;
        fake_icc[1][BUF_FULL / 4] = 0;
        icc.ok = 1;
        icc.fails = 0;
    }
    chk_bridge();
    rep_idle("done", 0);
}
