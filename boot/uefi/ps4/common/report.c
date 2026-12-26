/* SPDX-License-Identifier: GPL-3.0-or-later */
/* report.c - see report.h */
#include "report.h"
#include "../disp/uart.h"

#define REP_MAX 40

static struct {
    char name[20];
    int ok;
    char detail[120];
} rep[REP_MAX];
static int nrep;
static const char *tag = "TEST";
void (*rep_extra)(void);

int rep_streq(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

void rep_init(const char *t)
{
    tag = t;
    nrep = 0;
}

const char *rep_tag(void)
{
    return tag;
}

void rep_check(const char *name, int ok, const char *fmt, ...)
{
    __builtin_va_list ap;
    int i;

    for (i = 0; i < nrep; i++)
        if (rep_streq(rep[i].name, name))
            break;
    if (i == nrep) {
        if (nrep == REP_MAX)
            i = REP_MAX - 1;
        else
            nrep++;
    }
    d_snprintf(rep[i].name, sizeof(rep[i].name), "%s", name);
    rep[i].ok = ok;
    __builtin_va_start(ap, fmt);
    d_vsnprintf(rep[i].detail, sizeof(rep[i].detail), fmt, ap);
    __builtin_va_end(ap);
    dprintf("CHECK %s: %s (%s)\n", name, ok == REP_INFO ? "INFO" : ok == REP_WARN ? "WARN" : ok ? "OK" : "FAIL", rep[i].detail);
}

int rep_failed(void)
{
    int n = 0;
    for (int i = 0; i < nrep; i++)
        n += !rep[i].ok;
    return n;
}

void rep_summary(void)
{
    int first = -1, ok = 0;

    dlog("\n");
    dprintf("===== %s SUMMARY (uptime %lu ms) =====\n", tag, uart_ms());
    for (int i = 0; i < nrep; i++) {
        dprintf("  %-16s %-4s %s\n", rep[i].name,
                rep[i].ok == REP_INFO ? "INFO" : rep[i].ok == REP_WARN ? "WARN" : rep[i].ok ? "OK" : "FAIL", rep[i].detail);
        if (!rep[i].ok && first < 0)
            first = i;
        ok += !!rep[i].ok;
    }
    if (rep_extra)
        rep_extra();
    dprintf("  RESULT: %d OK/INFO/WARN, %d FAIL%s%s%s\n", ok, nrep - ok,
            first < 0 ? "" : " (first FAIL: ", first < 0 ? "" : rep[first].name, first < 0 ? "" : ")");
    dprintf("===== end of %s SUMMARY =====\n", tag);
}

void rep_idle(const char *msg, int (*poll)(void))
{
    u64 last;

    __asm__ volatile("cli");
    dprintf("%s %s\n", tag, msg);
    rep_summary();
    dprintf("%s: summary repeated every %d s\n", tag, REP_REPEAT_MS / 1000);
    last = d_msec();
    for (;;) {
        if (poll && poll())
            last = d_msec();
        if (d_msec() - last >= REP_REPEAT_MS) {
            rep_summary();
            last = d_msec();
        }
        __asm__ volatile("pause");
    }
}

const char *rep_cmdline(const unsigned char *bp)
{
    u64 cp;

    if (!bp)
        return 0;
    cp = *(const u32 *)(bp + 0x228) | (u64) * (const u32 *)(bp + 0xc8) << 32;
    return cp && cp < 1UL << 32 ? (const char *)cp : 0;
}
