/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: bs.c
/* Host tests for bs.c: handle database, device paths, protocol notify, events/timers/TPL,
 * configuration tables, misc. services and ExitBootServices. */
#include "shim.h"

#define GET_PROTOCOL  0x02
#define BY_DRIVER     0x10
#define G(x)          ((EFI_GUID *)&(x))

static EFI_GUID gA = {0xa0a0a0a0, 1, 2, {1, 2, 3, 4, 5, 6, 7, 8}};
static EFI_GUID gB = {0xb0b0b0b0, 1, 2, {1, 2, 3, 4, 5, 6, 7, 8}};
static EFI_GUID gC = {0xc0c0c0c0, 1, 2, {1, 2, 3, 4, 5, 6, 7, 8}};
static EFI_GUID gGrp = {0x6e0d0e0d, 1, 2, {1, 2, 3, 4, 5, 6, 7, 8}};
static const EFI_GUID gEbs = GUID_EVT_EBS, gVac = GUID_EVT_VAC;
static int ifA, ifA2, ifB, ifC, ifC2;

#define ACPI_ROOT(uid) DP_ACPI, DP_ACPI_HID, 12, 0, 0xD0, 0x41, 0x03, 0x0A, uid, 0, 0, 0
#define PCI(dev)       DP_HARDWARE, 1, 6, 0, 0, dev
#define FILE_A         DP_MEDIA, DP_MEDIA_FILEPATH, 8, 0, 'a', 0, 0, 0
#define END            DP_END, DP_END_ENTIRE, 4, 0
static UINT8 dp_root[] = {ACPI_ROOT(0), END};
static UINT8 dp_pci14[] = {ACPI_ROOT(0), PCI(0x14), END};
static UINT8 dp_pci15[] = {ACPI_ROOT(0), PCI(0x15), END};
static UINT8 q_pci14_file[] = {ACPI_ROOT(0), PCI(0x14), FILE_A, END};
static UINT8 q_pci15_file[] = {ACPI_ROOT(0), PCI(0x15), FILE_A, END};
static UINT8 q_pci16_file[] = {ACPI_ROOT(0), PCI(0x16), FILE_A, END};
static UINT8 q_root1[] = {ACPI_ROOT(1), END};

static int ebs_rt_calls;
void rt_exit_boot_services(void) { ebs_rt_calls++; }

static int ebs_usb_calls;
static EFI_STATUS ebs_usb_status;
EFI_STATUS usbboot_shutdown(void)
{
    ebs_usb_calls++;
    return ebs_usb_status;
}

static int order[16], norder;
static EFI_TPL order_tpl[16];

static void EFIAPI count_fn(EFI_EVENT ev, void *ctx)
{
    (void)ev;
    (*(int *)ctx)++;
}

static void EFIAPI record_fn(EFI_EVENT ev, void *ctx)
{
    (void)ev;
    if (norder < 16) {
        order_tpl[norder] = g_tpl;
        order[norder++] = (int)(UINTN)ctx;
    }
}

static int wait_calls;
static void EFIAPI wait_fn(EFI_EVENT ev, void *ctx)
{
    (void)ctx;
    if (++wait_calls >= 3)
        g_bs.SignalEvent(ev);
}

static int count_handles(void)
{
    EFI_HANDLE buf[64];
    UINTN sz = sizeof(buf);
    EFI_STATUS st = g_bs.LocateHandle(AllHandles, NULL, NULL, &sz, buf);
    return st == EFI_NOT_FOUND ? 0 : (int)(sz / sizeof(EFI_HANDLE));
}

static int st_crc_ok(void)
{
    EFI_SYSTEM_TABLE c = g_st;
    UINT32 crc = c.Hdr.CRC32;
    c.Hdr.CRC32 = 0;
    return crc32(&c, sizeof(c)) == crc;
}

static void test_tables(void)
{
    EFI_BOOT_SERVICES b = g_bs;
    UINT32 crc = b.Hdr.CRC32;
    void **slot = (void **)((UINT8 *)&g_bs + sizeof(EFI_TABLE_HEADER));
    UINTN nslots = (sizeof(g_bs) - sizeof(EFI_TABLE_HEADER)) / sizeof(void *);

    CHECK_EQ(g_bs.Hdr.Signature, EFI_BOOT_SERVICES_SIGNATURE);
    CHECK_EQ(g_bs.Hdr.HeaderSize, sizeof(g_bs));
    b.Hdr.CRC32 = 0;
    CHECK_EQ(crc32(&b, sizeof(b)), crc);
    CHECK_EQ(nslots, 44);
    for (UINTN i = 0; i < nslots; i++)
        CHECK(slot[i] != NULL);
    CHECK_ST(((EFI_STATUS (EFIAPI *)(void))g_bs.Reserved)(), EFI_UNSUPPORTED);

    CHECK_EQ(g_st.Hdr.Signature, EFI_SYSTEM_TABLE_SIGNATURE);
    CHECK(g_st.BootServices == &g_bs);
    CHECK(g_st.RuntimeServices == &g_rt);
    CHECK(g_st.ConfigurationTable != NULL);
    CHECK_EQ(g_st.NumberOfTableEntries, 0);
    CHECK(st_crc_ok());
    CHECK_EQ(g_tpl, TPL_APPLICATION);
    CHECK_EQ(g_bs_active, 1);
}

static void test_handles(void)
{
    EFI_HANDLE h = NULL, h2 = NULL, bogus, buf[64], *hb;
    EFI_GUID **pl;
    void *p, *info;
    UINTN sz, n;

    CHECK_ST(g_bs.InstallProtocolInterface(&h, &gA, 0, &ifA), EFI_SUCCESS);
    CHECK(h && handle_valid(h));
    CHECK_ST(g_bs.InstallProtocolInterface(&h, &gA, 0, &ifA), EFI_INVALID_PARAMETER);   /* duplicate */
    CHECK_ST(g_bs.InstallProtocolInterface(&h, &gB, 1, &ifB), EFI_INVALID_PARAMETER);   /* not NATIVE */
    CHECK_ST(g_bs.InstallProtocolInterface(NULL, &gB, 0, &ifB), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.InstallProtocolInterface(&h, NULL, 0, &ifB), EFI_INVALID_PARAMETER);
    bogus = (EFI_HANDLE)((UINT8 *)h + 8);
    CHECK(!handle_valid(bogus));
    CHECK_ST(g_bs.InstallProtocolInterface(&bogus, &gB, 0, &ifB), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.InstallProtocolInterface(&h, &gB, 0, NULL), EFI_SUCCESS);           /* NULL interface is legal */
    CHECK_ST(g_bs.InstallProtocolInterface(&h2, &gA, 0, &ifA2), EFI_SUCCESS);
    CHECK(h2 != h);

    /* HandleProtocol */
    CHECK_ST(g_bs.HandleProtocol(h, &gA, &p), EFI_SUCCESS);
    CHECK(p == &ifA);
    p = &p;
    CHECK_ST(g_bs.HandleProtocol(h, &gB, &p), EFI_SUCCESS);
    CHECK(p == NULL);
    p = &p;
    CHECK_ST(g_bs.HandleProtocol(h, &gC, &p), EFI_UNSUPPORTED);
    CHECK(p == NULL);
    CHECK_ST(g_bs.HandleProtocol(NULL, &gA, &p), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.HandleProtocol(bogus, &gA, &p), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.HandleProtocol(h, NULL, &p), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.HandleProtocol(h, &gA, NULL), EFI_INVALID_PARAMETER);
    CHECK(handle_find(h, &gA) == &ifA);
    CHECK(handle_find(h, &gC) == NULL);
    CHECK(handle_find(NULL, &gA) == NULL);
    CHECK(handle_find(h, NULL) == NULL);

    /* OpenProtocol / CloseProtocol / OpenProtocolInformation */
    p = NULL;
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h, NULL, GET_PROTOCOL), EFI_SUCCESS);
    CHECK(p == &ifA);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, NULL, h, NULL, EFI_OPEN_PROTOCOL_TEST_PROTOCOL), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocol(h, &gC, NULL, h, NULL, EFI_OPEN_PROTOCOL_TEST_PROTOCOL), EFI_UNSUPPORTED);
    p = &p;
    CHECK_ST(g_bs.OpenProtocol(h, &gC, &p, h, NULL, GET_PROTOCOL), EFI_UNSUPPORTED);
    CHECK(p == NULL);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h, NULL, 0), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, NULL, h, NULL, GET_PROTOCOL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.OpenProtocol(bogus, &gA, &p, h, NULL, GET_PROTOCOL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h, h2, BY_DRIVER), EFI_SUCCESS);
    CHECK(p == &ifA);
    CHECK_ST(g_bs.CloseProtocol(h, &gA, h, h2), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h, h2, BY_DRIVER | 0x20), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h2, h, BY_DRIVER), EFI_ACCESS_DENIED);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h, h2, BY_DRIVER | 0x20), EFI_ALREADY_STARTED);
    CHECK_ST(g_bs.CloseProtocol(h, &gA, h, h2), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h, h2, BY_DRIVER), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h, h2, BY_DRIVER), EFI_ALREADY_STARTED);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h2, h, BY_DRIVER), EFI_ACCESS_DENIED);
    /* exclusive: the owner is no real driver, so it cannot be disconnected */
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h2, NULL, 0x20), EFI_ACCESS_DENIED);
    CHECK_ST(g_bs.CloseProtocol(h, &gA, h, h2), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h2, NULL, 0x20), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseProtocol(h, &gA, h2, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocol(h, &gA, &p, h, h2, BY_DRIVER | 0x20), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocolInformation(h, &gA, &info, &n), EFI_SUCCESS);
    CHECK(n == 1 && ((EFI_OPEN_PROTOCOL_INFORMATION_ENTRY *)info)->OpenCount == 1);
    CHECK_ST(g_bs.FreePool(info), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseProtocol(h, &gA, h, h2), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseProtocol(h, &gA, NULL, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CloseProtocol(h, &gA, h, bogus), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CloseProtocol(h, &gC, h, NULL), EFI_NOT_FOUND);
    n = 99;
    CHECK_ST(g_bs.OpenProtocolInformation(h, &gA, &info, &n), EFI_SUCCESS);
    CHECK_EQ(n, 0);
    CHECK_ST(g_bs.FreePool(info), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocolInformation(h, &gC, &info, &n), EFI_NOT_FOUND);
    CHECK_ST(g_bs.ProtocolsPerHandle(h, &pl, &n), EFI_SUCCESS);
    CHECK_EQ(n, 2);
    CHECK(guid_eq(pl[0], &gA) && guid_eq(pl[1], &gB));
    CHECK_ST(g_bs.FreePool(pl), EFI_SUCCESS);
    CHECK_ST(g_bs.ProtocolsPerHandle(bogus, &pl, &n), EFI_INVALID_PARAMETER);

    /* LocateHandle / LocateHandleBuffer / LocateProtocol */
    sz = 0;
    CHECK_ST(g_bs.LocateHandle(ByProtocol, &gA, NULL, &sz, NULL), EFI_BUFFER_TOO_SMALL);
    CHECK_EQ(sz, 2 * sizeof(EFI_HANDLE));
    sz = sizeof(EFI_HANDLE);
    CHECK_ST(g_bs.LocateHandle(ByProtocol, &gA, NULL, &sz, buf), EFI_BUFFER_TOO_SMALL);
    CHECK_EQ(sz, 2 * sizeof(EFI_HANDLE));
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByProtocol, &gA, NULL, &sz, buf), EFI_SUCCESS);
    CHECK_EQ(sz, 2 * sizeof(EFI_HANDLE));
    CHECK((buf[0] == h && buf[1] == h2) || (buf[0] == h2 && buf[1] == h));
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByProtocol, &gB, NULL, &sz, buf), EFI_SUCCESS);
    CHECK(sz == sizeof(EFI_HANDLE) && buf[0] == h);
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByProtocol, &gC, NULL, &sz, buf), EFI_NOT_FOUND);
    CHECK_ST(g_bs.LocateHandle(ByProtocol, NULL, NULL, &sz, buf), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.LocateHandle(7, &gA, NULL, &sz, buf), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.LocateHandle(ByProtocol, &gA, NULL, NULL, buf), EFI_INVALID_PARAMETER);
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByProtocol, &gA, NULL, &sz, NULL), EFI_INVALID_PARAMETER);
    CHECK_EQ(count_handles(), 2);

    CHECK_ST(g_bs.LocateHandleBuffer(ByProtocol, &gA, NULL, &n, &hb), EFI_SUCCESS);
    CHECK(n == 2 && (hb[0] == h || hb[1] == h));
    CHECK_ST(g_bs.FreePool(hb), EFI_SUCCESS);
    CHECK_ST(g_bs.LocateHandleBuffer(AllHandles, NULL, NULL, &n, &hb), EFI_SUCCESS);
    CHECK_EQ(n, 2);
    CHECK_ST(g_bs.FreePool(hb), EFI_SUCCESS);
    hb = (EFI_HANDLE *)buf;
    CHECK_ST(g_bs.LocateHandleBuffer(ByProtocol, &gC, NULL, &n, &hb), EFI_NOT_FOUND);
    CHECK(n == 0 && hb == NULL);
    CHECK_ST(g_bs.LocateHandleBuffer(ByProtocol, &gA, NULL, NULL, &hb), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.LocateHandleBuffer(ByProtocol, &gA, NULL, &n, NULL), EFI_INVALID_PARAMETER);

    CHECK_ST(g_bs.LocateProtocol(&gA, NULL, &p), EFI_SUCCESS);
    CHECK(p == &ifA || p == &ifA2);
    p = &p;
    CHECK_ST(g_bs.LocateProtocol(&gC, NULL, &p), EFI_NOT_FOUND);
    CHECK(p == NULL);
    CHECK_ST(g_bs.LocateProtocol(&gA, NULL, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.LocateProtocol(NULL, NULL, &p), EFI_INVALID_PARAMETER);

    /* Reinstall / Uninstall; removing the last protocol destroys the handle. */
    CHECK_ST(g_bs.ReinstallProtocolInterface(h, &gA, &ifA, &ifA2), EFI_SUCCESS);
    CHECK(handle_find(h, &gA) == &ifA2);
    CHECK_ST(g_bs.ReinstallProtocolInterface(h, &gA, &ifA, &ifA2), EFI_NOT_FOUND);
    CHECK_ST(g_bs.ReinstallProtocolInterface(h, &gC, NULL, &ifC), EFI_NOT_FOUND);
    CHECK_ST(g_bs.ReinstallProtocolInterface(bogus, &gA, &ifA2, &ifA), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.UninstallProtocolInterface(h, &gA, &ifA), EFI_NOT_FOUND);
    CHECK_ST(g_bs.UninstallProtocolInterface(h, &gC, NULL), EFI_NOT_FOUND);
    CHECK_ST(g_bs.UninstallProtocolInterface(bogus, &gA, &ifA2), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.UninstallProtocolInterface(h, &gA, &ifA2), EFI_SUCCESS);
    CHECK(handle_valid(h));
    CHECK_ST(g_bs.UninstallProtocolInterface(h, &gB, NULL), EFI_SUCCESS);
    CHECK(!handle_valid(h));
    CHECK_ST(g_bs.HandleProtocol(h, &gB, &p), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.UninstallProtocolInterface(h2, &gA, &ifA2), EFI_SUCCESS);
    CHECK_EQ(count_handles(), 0);
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(AllHandles, NULL, NULL, &sz, buf), EFI_NOT_FOUND);
}

static void test_multiple(void)
{
    EFI_HANDLE m = NULL, m2 = NULL, s = NULL;
    EFI_GUID gs[9];

    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&m, G(gDevicePathGuid), dp_pci14, &gA, &ifA, NULL), EFI_SUCCESS);
    CHECK(handle_find(m, &gA) == &ifA && handle_find(m, &gDevicePathGuid) == dp_pci14);
    /* a new handle may not duplicate an existing device path */
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&m2, &gB, &ifB, G(gDevicePathGuid), dp_pci14, NULL),
             EFI_ALREADY_STARTED);
    CHECK(m2 == NULL);
    CHECK_EQ(count_handles(), 1);
    /* failure part-way through rolls back what was installed */
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&m, &gB, &ifB, &gA, &ifA, NULL), EFI_INVALID_PARAMETER);
    CHECK(handle_find(m, &gB) == NULL && handle_find(m, &gA) == &ifA);
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&m2, &gB, &ifB, &gB, &ifB, NULL), EFI_INVALID_PARAMETER);
    CHECK(m2 == NULL);
    CHECK_EQ(count_handles(), 1);
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(NULL, &gB, &ifB, NULL), EFI_INVALID_PARAMETER);
    for (int i = 0; i < 9; i++)
        gs[i] = (EFI_GUID){0x5000 + i, 0, 0, {0}};
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&m2, &gs[0], &ifB, &gs[1], &ifB, &gs[2], &ifB, &gs[3], &ifB,
                                                    &gs[4], &ifB, &gs[5], &ifB, &gs[6], &ifB, &gs[7], &ifB,
                                                    &gs[8], &ifB, NULL),
             EFI_OUT_OF_RESOURCES);
    CHECK(m2 == NULL);

    /* UninstallMultiple is all-or-nothing */
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(m, &gA, &ifA, G(gDevicePathGuid), dp_root, NULL),
             EFI_INVALID_PARAMETER);
    CHECK(handle_find(m, &gA) == &ifA && handle_find(m, &gDevicePathGuid) == dp_pci14);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(m, &gA, &ifA, &gA, &ifA, NULL), EFI_INVALID_PARAMETER);
    CHECK(handle_find(m, &gA) == &ifA);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(m, G(gDevicePathGuid), dp_pci14, &gA, &ifA, NULL), EFI_SUCCESS);
    CHECK(!handle_valid(m));

    /* regression: the only protocol is valid, a later one is missing -> nothing removed */
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&s, &gA, &ifA, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(s, &gA, &ifA, &gB, &ifB, NULL), EFI_INVALID_PARAMETER);
    CHECK(handle_valid(s) && handle_find(s, &gA) == &ifA);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(s, &gA, &ifA, NULL), EFI_SUCCESS);
    CHECK_EQ(count_handles(), 0);
}

static void test_exhaustion(void)
{
    EFI_HANDLE hs[65] = {0}, extra = NULL;
    EFI_GUID gs[9];
    int made = 0;

    for (int i = 0; i < 9; i++)
        gs[i] = (EFI_GUID){0x7000 + i, 0, 0, {0}};
    while (made < 65 && g_bs.InstallProtocolInterface(&hs[made], &gA, 0, &ifA) == EFI_SUCCESS)
        made++;
    CHECK_EQ(made, 64);
    CHECK(hs[64] == NULL);
    CHECK(strstr(unit_log, "out of UEFI handles") != NULL);
    for (int i = 0; i < made; i++)
        CHECK_ST(g_bs.UninstallProtocolInterface(hs[i], &gA, &ifA), EFI_SUCCESS);
    CHECK_EQ(count_handles(), 0);

    for (int i = 0; i < 8; i++)
        CHECK_ST(g_bs.InstallProtocolInterface(&extra, &gs[i], 0, &ifB), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallProtocolInterface(&extra, &gs[8], 0, &ifB), EFI_OUT_OF_RESOURCES);
    for (int i = 7; i >= 0; i--)
        CHECK_ST(g_bs.UninstallProtocolInterface(extra, &gs[i], &ifB), EFI_SUCCESS);
    CHECK(!handle_valid(extra));
}

static void test_device_path(void)
{
    EFI_HANDLE h1 = NULL, h2 = NULL, h3 = NULL, d;
    EFI_DEVICE_PATH *dp;

    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&h1, G(gDevicePathGuid), dp_root, &gA, &ifA, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&h2, G(gDevicePathGuid), dp_pci14, &gA, &ifA2, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&h3, G(gDevicePathGuid), dp_pci15, &gB, &ifB, NULL), EFI_SUCCESS);

    /* the longest matching prefix wins; the remaining path follows it */
    dp = (EFI_DEVICE_PATH *)q_pci14_file;
    CHECK_ST(efi_locate_device_path(&gA, &dp, &d), EFI_SUCCESS);
    CHECK(d == h2);
    CHECK((UINT8 *)dp == q_pci14_file + 18 && dp->Type == DP_MEDIA);
    dp = (EFI_DEVICE_PATH *)q_pci15_file;
    CHECK_ST(g_bs.LocateDevicePath(&gA, &dp, &d), EFI_SUCCESS);
    CHECK(d == h1 && (UINT8 *)dp == q_pci15_file + 12);
    dp = (EFI_DEVICE_PATH *)q_pci15_file;
    CHECK_ST(g_bs.LocateDevicePath(&gB, &dp, &d), EFI_SUCCESS);
    CHECK(d == h3 && (UINT8 *)dp == q_pci15_file + 18);
    dp = (EFI_DEVICE_PATH *)dp_pci14;          /* exact match: remaining path is the end node */
    CHECK_ST(g_bs.LocateDevicePath(&gA, &dp, &d), EFI_SUCCESS);
    CHECK(d == h2 && dp_is_end(dp));
    dp = (EFI_DEVICE_PATH *)q_pci16_file;
    CHECK_ST(g_bs.LocateDevicePath(&gB, &dp, &d), EFI_NOT_FOUND);
    CHECK((UINT8 *)dp == q_pci16_file);
    dp = (EFI_DEVICE_PATH *)q_root1;
    CHECK_ST(g_bs.LocateDevicePath(&gA, &dp, &d), EFI_NOT_FOUND);
    dp = (EFI_DEVICE_PATH *)q_pci14_file;
    CHECK_ST(g_bs.LocateDevicePath(&gC, &dp, &d), EFI_NOT_FOUND);
    CHECK_ST(g_bs.LocateDevicePath(&gA, &dp, NULL), EFI_INVALID_PARAMETER);
    CHECK((UINT8 *)dp == q_pci14_file);
    CHECK_ST(g_bs.LocateDevicePath(&gA, NULL, &d), EFI_INVALID_PARAMETER);
    dp = NULL;
    CHECK_ST(g_bs.LocateDevicePath(&gA, &dp, &d), EFI_INVALID_PARAMETER);
    dp = (EFI_DEVICE_PATH *)q_pci14_file;
    CHECK_ST(g_bs.LocateDevicePath(NULL, &dp, &d), EFI_INVALID_PARAMETER);
    /* the device path protocol itself can be searched for */
    dp = (EFI_DEVICE_PATH *)q_pci14_file;
    CHECK_ST(g_bs.LocateDevicePath(G(gDevicePathGuid), &dp, &d), EFI_SUCCESS);
    CHECK(d == h2);

    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(h1, G(gDevicePathGuid), dp_root, &gA, &ifA, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(h2, G(gDevicePathGuid), dp_pci14, &gA, &ifA2, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(h3, G(gDevicePathGuid), dp_pci15, &gB, &ifB, NULL), EFI_SUCCESS);
    CHECK_EQ(count_handles(), 0);
}

static void test_notify(void)
{
    EFI_HANDLE n1 = NULL, n2 = NULL, n3 = NULL, n4 = NULL, buf[64], *hb;
    EFI_EVENT ev, ev2;
    void *reg, *reg2, *p;
    int cnt = 0, cnt2 = 0;
    UINTN sz, n;

    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, count_fn, &cnt, &ev), EFI_SUCCESS);
    CHECK_ST(g_bs.RegisterProtocolNotify(&gC, ev, &reg), EFI_SUCCESS);
    CHECK_ST(g_bs.RegisterProtocolNotify(NULL, ev, &reg2), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.RegisterProtocolNotify(&gC, ev, NULL), EFI_INVALID_PARAMETER);
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByRegisterNotify, NULL, reg, &sz, buf), EFI_NOT_FOUND);
    CHECK_ST(g_bs.LocateHandle(ByRegisterNotify, NULL, &cnt, &sz, buf), EFI_INVALID_PARAMETER);

    CHECK_ST(g_bs.InstallProtocolInterface(&n1, &gC, 0, &ifC), EFI_SUCCESS);
    CHECK_EQ(cnt, 1);
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByRegisterNotify, NULL, reg, &sz, buf), EFI_SUCCESS);
    CHECK(sz == sizeof(EFI_HANDLE) && buf[0] == n1);
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByRegisterNotify, NULL, reg, &sz, buf), EFI_NOT_FOUND);
    CHECK_ST(g_bs.InstallProtocolInterface(&n1, &gA, 0, &ifA), EFI_SUCCESS);   /* other protocol: no notify */
    CHECK_EQ(cnt, 1);

    CHECK_ST(g_bs.InstallProtocolInterface(&n2, &gC, 0, &ifC2), EFI_SUCCESS);
    CHECK_EQ(cnt, 2);
    CHECK_ST(g_bs.LocateProtocol(&gC, reg, &p), EFI_SUCCESS);
    CHECK(p == &ifC2);
    p = &p;
    CHECK_ST(g_bs.LocateProtocol(&gC, reg, &p), EFI_NOT_FOUND);
    CHECK(p == NULL);

    /* a queued handle that lost the protocol is skipped */
    CHECK_ST(g_bs.InstallProtocolInterface(&n3, &gC, 0, &ifC), EFI_SUCCESS);
    CHECK_ST(g_bs.UninstallProtocolInterface(n3, &gC, &ifC), EFI_SUCCESS);
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByRegisterNotify, NULL, reg, &sz, buf), EFI_NOT_FOUND);
    /* ReinstallProtocolInterface notifies too */
    CHECK_ST(g_bs.ReinstallProtocolInterface(n2, &gC, &ifC2, &ifC), EFI_SUCCESS);
    CHECK_EQ(cnt, 4);
    CHECK_ST(g_bs.LocateHandleBuffer(ByRegisterNotify, NULL, reg, &n, &hb), EFI_SUCCESS);
    CHECK(n == 1 && hb[0] == n2);
    CHECK_ST(g_bs.FreePool(hb), EFI_SUCCESS);

    /* unregister (UEFI 2.x: Event == NULL) */
    CHECK_ST(g_bs.RegisterProtocolNotify(&gC, NULL, &reg), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallProtocolInterface(&n4, &gC, 0, &ifC), EFI_SUCCESS);
    CHECK_EQ(cnt, 4);
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByRegisterNotify, NULL, reg, &sz, buf), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.LocateProtocol(&gC, reg, &p), EFI_NOT_FOUND);
    CHECK_ST(g_bs.RegisterProtocolNotify(&gC, NULL, &reg), EFI_INVALID_PARAMETER);

    /* closing the event drops its registrations */
    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_SIGNAL, TPL_NOTIFY, count_fn, &cnt2, &ev2), EFI_SUCCESS);
    CHECK_ST(g_bs.RegisterProtocolNotify(&gC, ev2, &reg2), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseEvent(ev2), EFI_SUCCESS);
    CHECK_ST(g_bs.UninstallProtocolInterface(n4, &gC, &ifC), EFI_SUCCESS);
    n4 = NULL;
    CHECK_ST(g_bs.InstallProtocolInterface(&n4, &gC, 0, &ifC), EFI_SUCCESS);
    CHECK_EQ(cnt2, 0);
    sz = sizeof(buf);
    CHECK_ST(g_bs.LocateHandle(ByRegisterNotify, NULL, reg2, &sz, buf), EFI_INVALID_PARAMETER);

    CHECK_ST(g_bs.CloseEvent(ev), EFI_SUCCESS);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(n1, &gC, &ifC, &gA, &ifA, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.UninstallProtocolInterface(n2, &gC, &ifC), EFI_SUCCESS);
    CHECK_ST(g_bs.UninstallProtocolInterface(n4, &gC, &ifC), EFI_SUCCESS);
    CHECK_EQ(count_handles(), 0);
}

static void test_events(void)
{
    EFI_EVENT e, e2, s1, s2, w, evs[2];
    UINTN idx;
    EFI_TPL old;
    int x = 0;

    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, NULL, NULL, &e), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_SIGNAL, TPL_APPLICATION, count_fn, &x, &e), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_SIGNAL, TPL_HIGH_LEVEL, count_fn, &x, &e), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_SIGNAL | EVT_NOTIFY_WAIT, TPL_CALLBACK, count_fn, &x, &e),
             EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CreateEvent(0x1, 0, NULL, NULL, &e), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CreateEvent(0, 0, NULL, NULL, NULL), EFI_INVALID_PARAMETER);

    /* plain events */
    CHECK_ST(g_bs.CreateEvent(0, 0, NULL, NULL, &e), EFI_SUCCESS);
    CHECK_ST(g_bs.CreateEvent(0, 0, NULL, NULL, &e2), EFI_SUCCESS);
    CHECK_ST(g_bs.CheckEvent(e), EFI_NOT_READY);
    CHECK_ST(g_bs.SignalEvent(e), EFI_SUCCESS);
    CHECK_ST(g_bs.SignalEvent(e), EFI_SUCCESS);
    CHECK_ST(g_bs.CheckEvent(e), EFI_SUCCESS);
    CHECK_ST(g_bs.CheckEvent(e), EFI_NOT_READY);
    CHECK_ST(g_bs.SignalEvent(e2), EFI_SUCCESS);
    evs[0] = e;
    evs[1] = e2;
    idx = 99;
    CHECK_ST(g_bs.WaitForEvent(2, evs, &idx), EFI_SUCCESS);
    CHECK_EQ(idx, 1);
    CHECK_ST(g_bs.CheckEvent(e2), EFI_NOT_READY);
    CHECK_ST(g_bs.WaitForEvent(0, evs, &idx), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.WaitForEvent(1, NULL, &idx), EFI_INVALID_PARAMETER);
    old = g_bs.RaiseTPL(TPL_CALLBACK);
    CHECK_EQ(old, TPL_APPLICATION);
    CHECK_ST(g_bs.WaitForEvent(1, evs, &idx), EFI_UNSUPPORTED);
    g_bs.RestoreTPL(old);
    CHECK_EQ(g_tpl, TPL_APPLICATION);

    /* NOTIFY_SIGNAL: queued while the TPL is too high, highest TPL first */
    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, record_fn, (void *)1, &s1), EFI_SUCCESS);
    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_SIGNAL, TPL_NOTIFY, record_fn, (void *)2, &s2), EFI_SUCCESS);
    CHECK_ST(g_bs.CheckEvent(s1), EFI_INVALID_PARAMETER);
    evs[0] = s1;
    CHECK_ST(g_bs.WaitForEvent(1, evs, &idx), EFI_INVALID_PARAMETER);
    norder = 0;
    CHECK_ST(g_bs.SignalEvent(s1), EFI_SUCCESS);
    CHECK(norder == 1 && order[0] == 1 && order_tpl[0] == TPL_CALLBACK);
    CHECK_EQ(g_tpl, TPL_APPLICATION);
    norder = 0;
    old = g_bs.RaiseTPL(TPL_NOTIFY);
    g_bs.SignalEvent(s1);
    g_bs.SignalEvent(s1);
    g_bs.SignalEvent(s2);
    CHECK_EQ(norder, 0);
    g_bs.RestoreTPL(TPL_CALLBACK);
    CHECK(norder == 1 && order[0] == 2 && order_tpl[0] == TPL_NOTIFY);
    g_bs.RestoreTPL(old);
    CHECK(norder == 2 && order[1] == 1 && order_tpl[1] == TPL_CALLBACK);
    CHECK_EQ(g_tpl, TPL_APPLICATION);
    norder = 0;
    old = g_bs.RaiseTPL(TPL_HIGH_LEVEL);
    g_bs.SignalEvent(s1);
    g_bs.SignalEvent(s2);
    g_bs.RestoreTPL(old);
    CHECK(norder == 2 && order[0] == 2 && order[1] == 1);

    /* NOTIFY_WAIT: the notify function runs while the event is waited for */
    CHECK_ST(g_bs.CreateEvent(EVT_NOTIFY_WAIT, TPL_CALLBACK, wait_fn, NULL, &w), EFI_SUCCESS);
    UINTN log_before_wait = unit_log_len;
    wait_calls = 0;
    CHECK_ST(g_bs.CheckEvent(w), EFI_NOT_READY);
    CHECK_ST(g_bs.CheckEvent(w), EFI_NOT_READY);
    CHECK_ST(g_bs.CheckEvent(w), EFI_SUCCESS);
    CHECK_EQ(wait_calls, 3);
    CHECK_ST(g_bs.WaitForEvent(1, &w, &idx), EFI_SUCCESS);
    CHECK(wait_calls == 4 && idx == 0);
    CHECK(strstr(unit_log + log_before_wait, "BS: notify ") == NULL);
    CHECK(strstr(unit_log + log_before_wait, "WaitForEvent -> index 0 ") != NULL);
    CHECK_ST(g_bs.SignalEvent(w), EFI_SUCCESS);
    CHECK_ST(g_bs.CheckEvent(w), EFI_SUCCESS);
    CHECK_EQ(wait_calls, 4);

    /* closed events are invalid */
    CHECK_ST(g_bs.CloseEvent(e), EFI_SUCCESS);
    CHECK_ST(g_bs.SignalEvent(e), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CheckEvent(e), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.SetTimer(e, TimerRelative, 0), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CloseEvent(e), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CloseEvent(NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CloseEvent((EFI_EVENT)&x), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CloseEvent(e2), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseEvent(s1), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseEvent(s2), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseEvent(w), EFI_SUCCESS);
}

static void test_timers(void)
{
    EFI_EVENT t, p, plain;
    UINTN idx;
    int ticks = 0, frozen;

    CHECK_ST(g_bs.CreateEvent(EVT_TIMER, 0, NULL, NULL, &t), EFI_SUCCESS);
    CHECK_ST(g_bs.SetTimer(t, TimerRelative, 10000), EFI_SUCCESS);       /* 1 ms */
    CHECK_ST(g_bs.CheckEvent(t), EFI_NOT_READY);
    CHECK_ST(g_bs.Stall(3000), EFI_SUCCESS);
    CHECK_ST(g_bs.CheckEvent(t), EFI_SUCCESS);
    CHECK_ST(g_bs.Stall(2000), EFI_SUCCESS);
    CHECK_ST(g_bs.CheckEvent(t), EFI_NOT_READY);                         /* one-shot */
    CHECK_ST(g_bs.SetTimer(t, TimerRelative, 0), EFI_SUCCESS);
    CHECK_ST(g_bs.WaitForEvent(1, &t, &idx), EFI_SUCCESS);
    CHECK_ST(g_bs.SetTimer(t, TimerRelative, 10000), EFI_SUCCESS);
    CHECK_ST(g_bs.SetTimer(t, TimerCancel, 0), EFI_SUCCESS);
    CHECK_ST(g_bs.Stall(3000), EFI_SUCCESS);
    CHECK_ST(g_bs.CheckEvent(t), EFI_NOT_READY);
    CHECK_ST(g_bs.SetTimer(t, 3, 0), EFI_INVALID_PARAMETER);

    CHECK_ST(g_bs.CreateEvent(0, 0, NULL, NULL, &plain), EFI_SUCCESS);
    CHECK_ST(g_bs.SetTimer(plain, TimerRelative, 0), EFI_INVALID_PARAMETER);

    /* periodic timer with a notify function, dispatched while stalling */
    CHECK_ST(g_bs.CreateEvent(EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, count_fn, &ticks, &p), EFI_SUCCESS);
    CHECK_ST(g_bs.SetTimer(p, TimerPeriodic, 10000), EFI_SUCCESS);
    CHECK_ST(g_bs.Stall(20500), EFI_SUCCESS);
    CHECK(ticks >= 5 && ticks <= 21);
    CHECK_ST(g_bs.SetTimer(p, TimerCancel, 0), EFI_SUCCESS);
    frozen = ticks;
    CHECK_ST(g_bs.Stall(3000), EFI_SUCCESS);
    CHECK_EQ(ticks, frozen);
    /* no dispatch while the TPL blocks it; delivered on RestoreTPL */
    ticks = 0;
    CHECK_ST(g_bs.SetTimer(p, TimerRelative, 0), EFI_SUCCESS);
    {
        EFI_TPL old = g_bs.RaiseTPL(TPL_NOTIFY);
        g_bs.Stall(1000);
        CHECK_EQ(ticks, 0);
        g_bs.RestoreTPL(old);
    }
    CHECK_EQ(ticks, 1);

    CHECK_ST(g_bs.CloseEvent(t), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseEvent(p), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseEvent(plain), EFI_SUCCESS);
}

static void test_groups_and_config(void)
{
    EFI_EVENT g1, g2, g3, bad;
    int t1, t2, tt[40];
    EFI_GUID gs[33];

    CHECK_ST(g_bs.CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, record_fn, (void *)10, &gGrp, &g1), EFI_SUCCESS);
    CHECK_ST(g_bs.CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_NOTIFY, record_fn, (void *)11, &gGrp, &g2), EFI_SUCCESS);
    CHECK_ST(g_bs.CreateEventEx(0, 0, NULL, NULL, &gGrp, &g3), EFI_SUCCESS);
    CHECK_ST(g_bs.CreateEventEx(EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_CALLBACK, record_fn, NULL, &gGrp, &bad),
             EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CreateEventEx(EVT_SIGNAL_VIRTUAL_ADDRESS_CHANGE, TPL_CALLBACK, record_fn, NULL, &gGrp, &bad),
             EFI_INVALID_PARAMETER);
    norder = 0;
    CHECK_ST(g_bs.SignalEvent(g1), EFI_SUCCESS);              /* signals the whole group */
    CHECK(norder == 2 && order[0] == 11 && order[1] == 10);
    CHECK_ST(g_bs.CheckEvent(g3), EFI_SUCCESS);
    CHECK_ST(g_bs.CheckEvent(g3), EFI_NOT_READY);

    /* InstallConfigurationTable: add / replace / remove, signals the GUID's group */
    norder = 0;
    CHECK_ST(efi_install_config_table(&gGrp, &t1), EFI_SUCCESS);
    CHECK_EQ(norder, 2);
    CHECK_EQ(g_st.NumberOfTableEntries, 1);
    CHECK(guid_eq(&g_st.ConfigurationTable[0].VendorGuid, &gGrp) && g_st.ConfigurationTable[0].VendorTable == &t1);
    CHECK(st_crc_ok());
    CHECK_ST(g_bs.InstallConfigurationTable(&gA, &t2), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallConfigurationTable(&gGrp, &t2), EFI_SUCCESS);
    CHECK(g_st.NumberOfTableEntries == 2 && g_st.ConfigurationTable[0].VendorTable == &t2);
    CHECK_ST(g_bs.InstallConfigurationTable(&gGrp, NULL), EFI_SUCCESS);
    CHECK(g_st.NumberOfTableEntries == 1 && guid_eq(&g_st.ConfigurationTable[0].VendorGuid, &gA));
    CHECK(st_crc_ok());
    CHECK_ST(g_bs.InstallConfigurationTable(&gGrp, NULL), EFI_NOT_FOUND);
    CHECK_ST(g_bs.InstallConfigurationTable(NULL, &t1), EFI_INVALID_PARAMETER);
    CHECK_EQ(norder, 6);                                     /* 3 successful changes of gGrp x 2 events */
    CHECK_ST(g_bs.InstallConfigurationTable(&gA, NULL), EFI_SUCCESS);
    CHECK_EQ(g_st.NumberOfTableEntries, 0);
    for (int i = 0; i < 33; i++)
        gs[i] = (EFI_GUID){0x9000 + i, 0, 0, {0}};
    for (int i = 0; i < 32; i++)
        CHECK_ST(g_bs.InstallConfigurationTable(&gs[i], &tt[i]), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallConfigurationTable(&gs[32], &tt[32]), EFI_OUT_OF_RESOURCES);
    CHECK_ST(g_bs.InstallConfigurationTable(&gs[5], NULL), EFI_SUCCESS);
    CHECK_EQ(g_st.NumberOfTableEntries, 31);
    for (int i = 0; i < 31; i++) {
        int j = i < 5 ? i : i + 1;
        CHECK(guid_eq(&g_st.ConfigurationTable[i].VendorGuid, &gs[j]) && g_st.ConfigurationTable[i].VendorTable == &tt[j]);
    }
    for (int i = 0; i < 32; i++)
        if (i != 5)
            CHECK_ST(g_bs.InstallConfigurationTable(&gs[i], NULL), EFI_SUCCESS);
    CHECK_EQ(g_st.NumberOfTableEntries, 0);
    CHECK(st_crc_ok());

    CHECK_ST(g_bs.CloseEvent(g1), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseEvent(g2), EFI_SUCCESS);
    CHECK_ST(g_bs.CloseEvent(g3), EFI_SUCCESS);
}

static void test_misc(void)
{
    char s[] = "abcdef";
    UINT8 m[8];
    UINT32 crc = 0;
    UINT64 c1, c2;
    EFI_HANDLE h = NULL;
    EFI_TPL old;

    CHECK_ST(g_bs.CalculateCrc32("123456789", 9, &crc), EFI_SUCCESS);
    CHECK_EQ(crc, 0xCBF43926);
    CHECK_ST(g_bs.CalculateCrc32("x", 0, &crc), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CalculateCrc32(NULL, 1, &crc), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CalculateCrc32("x", 1, NULL), EFI_INVALID_PARAMETER);
    g_bs.CopyMem(s + 1, s, 5);
    CHECK(!memcmp(s, "aabcde", 7));
    g_bs.CopyMem(s, s + 2, 4);
    CHECK(!memcmp(s, "bcdede", 7));
    g_bs.SetMem(m, sizeof(m), 0x5A);
    CHECK(m[0] == 0x5A && m[7] == 0x5A);
    CHECK_ST(g_bs.GetNextMonotonicCount(&c1), EFI_SUCCESS);
    CHECK_ST(g_bs.GetNextMonotonicCount(&c2), EFI_SUCCESS);
    CHECK(c2 > c1);
    CHECK_ST(g_bs.GetNextMonotonicCount(NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.SetWatchdogTimer(300, 0, 0, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallProtocolInterface(&h, &gA, 0, &ifA), EFI_SUCCESS);
    CHECK_ST(g_bs.ConnectController(h, NULL, NULL, 1), EFI_SUCCESS);
    CHECK_ST(g_bs.ConnectController(NULL, NULL, NULL, 1), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.DisconnectController(h, NULL, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.DisconnectController((EFI_HANDLE)&ifA, NULL, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.UninstallProtocolInterface(h, &gA, &ifA), EFI_SUCCESS);
    old = g_bs.RaiseTPL(TPL_NOTIFY);
    CHECK_EQ(g_bs.RaiseTPL(TPL_HIGH_LEVEL), TPL_NOTIFY);
    g_bs.RestoreTPL(TPL_NOTIFY);
    g_bs.RestoreTPL(old);
    CHECK_EQ(g_tpl, TPL_APPLICATION);
}

static void test_exit_boot_services(void)
{
    EFI_EVENT e1, e2, e3, e4, per, bad;
    int ebs1 = 0, ebs2 = 0, vac1 = 0, vac2 = 0, ticks = 0;
    UINT64 key = g_map_key;

    CHECK_ST(g_bs.CreateEvent(EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, count_fn, &ebs1, &e1), EFI_SUCCESS);
    CHECK_ST(g_bs.CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, count_fn, &ebs2, &gEbs, &e2), EFI_SUCCESS);
    CHECK_ST(g_bs.CreateEvent(EVT_SIGNAL_VIRTUAL_ADDRESS_CHANGE, TPL_NOTIFY, count_fn, &vac1, &e3), EFI_SUCCESS);
    CHECK_ST(g_bs.CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_CALLBACK, count_fn, &vac2, &gVac, &e4), EFI_SUCCESS);
    CHECK_ST(g_bs.CreateEvent(EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_APPLICATION, count_fn, &ebs1, &bad),
             EFI_INVALID_PARAMETER);
    CHECK_ST(g_bs.CreateEvent(EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, count_fn, &ticks, &per), EFI_SUCCESS);
    CHECK_ST(g_bs.SetTimer(per, TimerPeriodic, 10000), EFI_SUCCESS);

    CHECK_ST(g_bs.ExitBootServices(NULL, key + 1), EFI_INVALID_PARAMETER);
    CHECK(ebs1 == 0 && ebs2 == 0 && ebs_rt_calls == 0 && g_bs_active == 1);
    CHECK_EQ(ebs_usb_calls, 0);

    ebs_usb_status = EFI_DEVICE_ERROR;
    CHECK_ST(g_bs.ExitBootServices(NULL, key), EFI_DEVICE_ERROR);
    CHECK(ebs1 == 0 && ebs2 == 0 && ebs_rt_calls == 0 && g_bs_active == 1);
    CHECK(strstr(unit_log, "ExitBootServices() done") == NULL);
    ebs_usb_status = EFI_SUCCESS;
    CHECK_ST(g_bs.ExitBootServices(NULL, key), EFI_SUCCESS);
    CHECK(ebs1 == 1 && ebs2 == 1 && vac1 == 0 && vac2 == 0);
    CHECK_EQ(ebs_rt_calls, 1);
    CHECK_EQ(g_bs_active, 0);
    CHECK(strstr(unit_log, "ExitBootServices() done") != NULL);
    CHECK(!g_st.BootServices && !g_st.ConIn && !g_st.ConOut && !g_st.StdErr);
    CHECK_ST(g_bs.ExitBootServices(NULL, key), EFI_SUCCESS);
    CHECK(ebs1 == 1 && ebs2 == 1 && ebs_rt_calls == 1);
    CHECK_EQ(ebs_usb_calls, 2);

    /* timers are dead after ExitBootServices */
    ticks = 0;
    for (UINT64 end = rdtsc() + tsc_us(3000); rdtsc() < end;)
        events_poll();
    CHECK_EQ(ticks, 0);

    /* rt.c signals the VirtualAddressChange group from SetVirtualAddressMap */
    signal_group(&gVac);
    CHECK(vac1 == 1 && vac2 == 1);
    CHECK_EQ(g_tpl, TPL_APPLICATION);
}

int main(void)
{
    setenv("UNIT_QUIET", "1", 1);
    bs_init();
    g_debug = 2;                /* exercise the trace paths too */
    test_tables();
    test_handles();
    test_multiple();
    test_exhaustion();
    test_device_path();
    test_notify();
    test_events();
    test_timers();
    test_groups_and_config();
    test_misc();
    CHECK(strstr(unit_log, "LocateDevicePath(") != NULL);
    CHECK(strstr(unit_log, "HandleProtocol(") != NULL);
    test_exit_boot_services();
    CHECK(strstr(unit_log, "BS (after ExitBootServices!)") != NULL);
    CHECK_EQ(unit_pool_outstanding(), 0);
    return unit_report();
}
