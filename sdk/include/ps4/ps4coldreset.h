/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

/*
 * Kernel-only contract between the PS4 warm restart in NTOS and pci.sys, which
 * resets the console through its EMC. The restart notifies this callback object
 * with a claim as the first argument. pci.sys fills ColdReset in and from then
 * on leaves a reset of the system to the claimer; no answer leaves it NULL.
 */
#define PS4_COLD_RESET_CALLBACK L"\\Callback\\Ps4ColdReset"

typedef struct _PS4_COLD_RESET_CLAIM
{
    /* Any IRQL, also with the other processors frozen. Returns if the console still runs. */
    VOID (NTAPI *ColdReset)(VOID);
} PS4_COLD_RESET_CLAIM, *PPS4_COLD_RESET_CLAIM;
