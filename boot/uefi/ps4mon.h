/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ps4mon.h - option "mon": memory watch on a CPU hidden from the OS (ps4mon.c). */
#ifndef PS4MON_H
#define PS4MON_H

struct mon_cfg {
    UINT64 fb, fb_size;     /* scanout buffer: odd pixels */
    UINT64 c0, c1;          /* canary range, filled with address ^ key */
    UINT64 gpu, ahci;       /* register bases for the heartbeat / port watch, 0: none */
    UINT32 fb_pitch, ahci_pi;
    int pci;                /* PS4: watch PCI command registers through ECAM */
};

int mon_start(const struct mon_cfg *c);  /* 1: running */
int mon_filled(void);                    /* canary written */
void mon_ebs(void);                      /* ExitBootServices() now */

#endif
