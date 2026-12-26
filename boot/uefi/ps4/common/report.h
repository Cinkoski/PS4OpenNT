/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * report.h - plain-text results for the PS4 test payloads (UART/screen via
 * dlog): one line per check, a SUMMARY block and an idle loop that repeats
 * the summary, so a terminal opened late still shows the result.
 */
#ifndef COMMON_REPORT_H
#define COMMON_REPORT_H

#include "../disp/dint.h"

#define REP_INFO 2      /* rep_check() ok value: informational, not a failure */
#define REP_WARN 3      /* rep_check() ok value: warning, not counted as a failure */

void rep_init(const char *tag);
const char *rep_tag(void);
/* "CHECK NAME: OK (detail)"; a check of the same name replaces the old one. */
void rep_check(const char *name, int ok, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
int rep_failed(void);
/* Printed inside the summary after the checks (e.g. the variant table). */
extern void (*rep_extra)(void);
void rep_summary(void);
/* Prints "TAG <msg>" and the summary, then repeats the summary every
 * REP_REPEAT_MS forever; poll (may be 0) is called continuously and may
 * return 1 to postpone the next repetition (someone is typing). */
#define REP_REPEAT_MS 10000
void rep_idle(const char *msg, int (*poll)(void)) __attribute__((noreturn));
/* Reads the kernel command line out of the Linux boot_params (or 0). */
const char *rep_cmdline(const unsigned char *bp);
int rep_streq(const char *a, const char *b);

#endif
