/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * shim.h - host unit-test support for stub modules (built with -DUNIT_TEST,
 * ASan/UBSan). Include this instead of stub.h in test/unit/test_*.c.
 * Every function declared in stub.h has a weak fake in shim.c; modules listed
 * on the test's "// UNIT-MODULES: a.c b.c" line override them.
 */
#ifndef UNIT_SHIM_H
#define UNIT_SHIM_H

/* System headers first: stub.h hides visibility and redefines a few macros. */
#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#undef NULL
#undef offsetof
#undef va_start
#undef va_arg
#undef va_end
#include "stub.h"
#pragma GCC visibility pop

extern int unit_failures, unit_checks;

#define CHECK(c) do { unit_checks++; if (!(c)) { unit_failures++; \
    fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { UINT64 _a = (UINT64)(a), _b = (UINT64)(b); unit_checks++; if (_a != _b) { \
    unit_failures++; fprintf(stderr, "%s:%d: CHECK_EQ(%s, %s) failed: 0x%lx != 0x%lx\n", \
    __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)
#define CHECK_ST(e, s) do { EFI_STATUS _g = (e), _w = (s); unit_checks++; if (_g != _w) { \
    unit_failures++; fprintf(stderr, "%s:%d: %s = %s, expected %s\n", __FILE__, __LINE__, #e, \
    st_str(_g), st_str(_w)); } } while (0)

/* Prints a summary; use as "return unit_report();" at the end of main. */
int unit_report(void);

/* Files: unit_path("BUILD", "boot.cpio"), unit_path("ISO", "boot.wim"). */
void *unit_read_file(const char *path, UINTN *size);    /* aborts if missing; free() it */
const char *unit_path(const char *env, const char *rel); /* 8 rotating static buffers */
int unit_exists(const char *path);

/* UART fakes: uart_putc appends to unit_out, uart_getc pops unit_in_push'ed bytes. */
#define UNIT_OUT_MAX (1u << 20)
extern char unit_out[UNIT_OUT_MAX + 1];   /* always NUL-terminated */
extern UINTN unit_out_len;
void unit_out_reset(void);
void unit_in_push(const void *p, UINTN n);
UINTN unit_in_pending(void);
extern UINT64 unit_baud;                  /* last uart_set_baud() */

/* kprintf output, also echoed to stderr unless UNIT_QUIET is set. */
extern char unit_log[UNIT_OUT_MAX + 1];
extern UINTN unit_log_len;
void unit_log_reset(void);

/* Fills g_st/g_bs with fakes (handle DB, events, pool/pages) and sets
 * g_st.BootServices=&g_bs, g_st.RuntimeServices=&g_rt, g_bs_active=1.
 * Real modules' efi_* functions are used where linked. */
void unit_setup_bs(void);
UINTN unit_pool_outstanding(void);   /* fake-pool allocations not yet freed */

#endif
