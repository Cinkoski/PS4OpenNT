/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES:
/* Self-test of the unit-test shim (no stub modules linked). */
#include "shim.h"

static const EFI_GUID g_a = { 1, 2, 3, { 4, 5, 6, 7, 8, 9, 10, 11 } };
static const EFI_GUID g_b = { 9, 9, 9, { 9, 9, 9, 9, 9, 9, 9, 9 } };
static int notified;
static void EFIAPI notify(EFI_EVENT e, void *ctx) { (void)e; (*(int *)ctx)++; }

struct dp2 { EFI_DEVICE_PATH vendor; EFI_GUID g; EFI_DEVICE_PATH end; } __attribute__((packed));
struct dp3 { EFI_DEVICE_PATH vendor; EFI_GUID g; EFI_DEVICE_PATH fp; CHAR16 name[4]; EFI_DEVICE_PATH end; }
    __attribute__((packed));

static int jumped(jmp_buf_t *jb, volatile int *depth)
{
    (*depth)++;
    stub_longjmp(jb, 0);
}

int main(void)
{
    unit_setup_bs();
    CHECK(g_tsc_hz > 100000000);
    CHECK_EQ(crc32("123456789", 9), 0xcbf43926);

    /* printf extensions */
    unit_log_reset();
    CHAR16 w[] = { 'H', 'i', 0 };
    kprintf("[%pG|%pW|%-4s|%04x|%lu|%*d]", &g_a, w, "ab", 0x2a, 123456789012UL, 3, 7);
    CHECK(strcmp(unit_log, "[00000001-0002-0003-0405-060708090a0b|Hi|ab  |002a|123456789012|  7]") == 0);

    /* UART */
    unit_out_reset();
    uart_putc('x');
    CHECK(strcmp(unit_out, "x") == 0);
    unit_in_push("ab", 2);
    CHECK_EQ(uart_getc(), 'a');
    CHECK_EQ(uart_getc(), 'b');
    CHECK_EQ((UINT64)(INT64)uart_getc(), (UINT64)-1);

    /* handle DB + LocateDevicePath longest prefix */
    struct dp2 vol = { { DP_HARDWARE, DP_HW_VENDOR, { 20, 0 } }, GUID_PS4_CPIO, { DP_END, DP_END_ENTIRE, { 4, 0 } } };
    struct dp3 file = { { DP_HARDWARE, DP_HW_VENDOR, { 20, 0 } }, GUID_PS4_CPIO,
                        { DP_MEDIA, DP_MEDIA_FILEPATH, { 12, 0 } }, { 'a', '.', 'e', 0 },
                        { DP_END, DP_END_ENTIRE, { 4, 0 } } };
    EFI_HANDLE h = NULL, h2 = NULL;
    EFI_GUID dpg = GUID_DEVICE_PATH, a = g_a, b = g_b;
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&h, &dpg, &vol, &a, (void *)1, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallProtocolInterface(&h2, &b, 0, (void *)2), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallProtocolInterface(&h, &a, 0, (void *)3), EFI_INVALID_PARAMETER);
    void *p;
    CHECK_ST(g_bs.HandleProtocol(h, &a, &p), EFI_SUCCESS);
    CHECK_EQ(p, 1);
    CHECK_ST(g_bs.HandleProtocol(h, &b, &p), EFI_UNSUPPORTED);
    EFI_DEVICE_PATH *rem = &file.vendor;
    EFI_HANDLE dev;
    CHECK_ST(g_bs.LocateDevicePath(&a, &rem, &dev), EFI_SUCCESS);
    CHECK(dev == h && rem == &file.fp);
    rem = &file.vendor;
    CHECK_ST(g_bs.LocateDevicePath(&b, &rem, &dev), EFI_NOT_FOUND);
    UINTN n;
    EFI_HANDLE *hb;
    CHECK_ST(g_bs.LocateHandleBuffer(AllHandles, NULL, NULL, &n, &hb), EFI_SUCCESS);
    CHECK_EQ(n, 2);
    g_bs.FreePool(hb);
    CHECK_EQ(unit_pool_outstanding(), 0);

    /* events */
    EFI_EVENT ev, tev;
    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, notify, &notified, &ev), EFI_SUCCESS);
    g_bs.SignalEvent(ev);
    CHECK_EQ(notified, 1);
    g_bs.CloseEvent(ev);
    CHECK_ST(g_bs.CreateEvent(EVT_TIMER, 0, NULL, NULL, &tev), EFI_SUCCESS);
    CHECK_ST(g_bs.SetTimer(tev, TimerRelative, 10000), EFI_SUCCESS);   /* 1 ms */
    CHECK_ST(g_bs.WaitForEvent(1, &tev, &n), EFI_SUCCESS);
    g_bs.CloseEvent(tev);

    /* pages */
    EFI_PHYSICAL_ADDRESS pa = 0xffffffff;
    CHECK_ST(g_bs.AllocatePages(AllocateMaxAddress, EfiLoaderData, 3, &pa), EFI_SUCCESS);
    CHECK(pa < 0x100000000ULL && !(pa & 0xfff));
    memset((void *)pa, 0xcc, 3 * 4096);
    CHECK_ST(g_bs.FreePages(pa, 3), EFI_SUCCESS);

    /* setjmp/longjmp */
    jmp_buf_t jb;
    volatile int depth = 0;
    int r = stub_setjmp(&jb);
    if (r == 0) jumped(&jb, &depth);
    CHECK_EQ(r, 1);
    CHECK_EQ(depth, 1);

    g_bs.UninstallMultipleProtocolInterfaces(h, &dpg, &vol, &a, (void *)1, NULL);
    g_bs.UninstallProtocolInterface(h2, &b, (void *)2);

    /* CHAR16 wcslen must not be ASan's 32-bit wchar_t interceptor */
    static const CHAR16 w3[] = { 'a', 'b', 'c', 0 };
    CHECK_EQ(wcslen(w3), 3);
    return unit_report();
}
