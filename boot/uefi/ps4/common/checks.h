/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * checks.h - diagnostics shared by the PS4 test payloads; every function
 * logs its details and records CHECK lines through report.h.
 */
#ifndef COMMON_CHECKS_H
#define COMMON_CHECKS_H

#include "report.h"
#include "../disp/disp.h"

#define CHK_GPU_FIXED 0xE4800000UL     /* GPU register BAR as ps4-kexec uses it */

/* pcichk.c (ECAM and GPU registers go through disp_va) */
u32 chk_cfg_rd(int ecam, u32 b, u32 d, u32 f, u32 r);
void chk_cfg_wr(int ecam, u32 b, u32 d, u32 f, u32 r, u32 v);
int chk_pci_scan(u32 bus, int ecam);    /* prints every function, returns count */
void chk_pci(int ecam_ok);              /* PCI-CF8, PCI-ECAM, GPU-PCI */
u64 chk_gpu(void);                      /* GPU-BAR, GPU-REGS, FB-LOCATION, CRTC; BAR or 0 */
extern u64 chk_gpu_bar;

/* bridgechk.c (ICC must be initialised) */
int chk_bridge(void);                   /* BRIDGE-DETECT, BRIDGE-REGS; detect result */
int chk_bridge_rd(u16 reg, u8 *v);      /* ICC_I2C_E_* or 0 */
int chk_bridge_wr(u16 reg, u8 v);

/* disprun.c: disp_init() with STAGE lines and a per-stage watchdog */
const char *dr_stage_name(int s);
int disp_run(const char *opts, struct disp_fb *fb);
extern int dr_first_stage, dr_first_err;   /* first failed stage (0 = none) */
extern int dr_bridge_ok;                    /* DS_BRIDGE reported success */
extern int dr_unverified;                   /* picture expected, link not confirmed (WARN) */
extern int dr_last_stage;                   /* last stage reported (0 = none yet) */
extern unsigned long dr_stage_ms;           /* watchdog per stage, 0 = off */
extern void (*dr_stage_cb)(int stage, int err);

#endif
