/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: bs.c rt.c image.c bootmgr.c
/*
 * UEFI BootNext/BootOrder parsing, load options and ordered fallback.
 */
#include "shim.h"

typedef struct {
    EFI_FILE_PROTOCOL protocol;
    UINT8 data[0x400];
    UINT64 size, position;
} test_file_t;

static test_file_t test_file;
static EFI_SIMPLE_FILE_SYSTEM_PROTOCOL fake_sfs;
static EFI_GUID global_guid = GUID_GLOBAL_VAR;

static UINTN pe_size;
EFI_STATUS storage_connect_all(void) { return EFI_SUCCESS; }

static void wr16(void *p, UINT16 v) { memcpy(p, &v, 2); }
static void wr32(void *p, UINT32 v) { memcpy(p, &v, 4); }
static void wr64(void *p, UINT64 v) { memcpy(p, &v, 8); }

static EFI_STATUS EFIAPI file_close(EFI_FILE_PROTOCOL *This)
{
    (void)This;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI file_read(EFI_FILE_PROTOCOL *This, UINTN *Size, void *Buffer)
{
    (void)This;
    UINTN n = MIN(*Size, test_file.size - test_file.position);
    if (n && !Buffer)
        return EFI_INVALID_PARAMETER;
    memcpy(Buffer, test_file.data + test_file.position, n);
    test_file.position += n;
    *Size = n;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI file_get_info(EFI_FILE_PROTOCOL *This, EFI_GUID *Type, UINTN *Size, void *Buffer)
{
    UINTN need = offsetof(EFI_FILE_INFO, FileName) + 2 * sizeof(CHAR16);
    EFI_FILE_INFO *info = Buffer;
    (void)This;
    if (!guid_eq(Type, &gFileInfoGuid))
        return EFI_UNSUPPORTED;
    if (*Size < need) {
        *Size = need;
        return EFI_BUFFER_TOO_SMALL;
    }
    memset(info, 0, need);
    info->Size = need;
    info->FileSize = test_file.size;
    info->PhysicalSize = test_file.size;
    *Size = need;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI root_open(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle,
                                   CHAR16 *Name, UINT64 Mode, UINT64 Attributes)
{
    (void)This;
    (void)Mode;
    (void)Attributes;
    if (Name[0] != '\\' || memcmp(Name, u"\\test.efi", 10 * sizeof(CHAR16))) {
        *NewHandle = NULL;
        return EFI_NOT_FOUND;
    }
    test_file.position = 0;
    *NewHandle = &test_file.protocol;
    return EFI_SUCCESS;
}

static EFI_FILE_PROTOCOL root = {
    .Revision = 0x10000,
    .Open = root_open,
    .Close = file_close
};

static EFI_STATUS EFIAPI open_volume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **Root)
{
    (void)This;
    *Root = &root;
    return EFI_SUCCESS;
}

static void build_pe(void)
{
    UINT8 code[] = { 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xC3 };
    UINT8 *f = test_file.data;
    const UINT32 nt = 0x40, oh = nt + 24, section = oh + 240;

    memset(f, 0, sizeof(test_file.data));
    wr64(code + 2, EFI_OUT_OF_RESOURCES);
    f[0] = 'M';
    f[1] = 'Z';
    wr32(f + 0x3C, nt);
    memcpy(f + nt, "PE\0\0", 4);
    wr16(f + nt + 4, 0x8664);
    wr16(f + nt + 6, 1);
    wr16(f + nt + 20, 240);
    wr16(f + nt + 22, 0x22);
    wr16(f + oh, 0x20B);
    wr32(f + oh + 16, 0x1000);
    wr64(f + oh + 24, 0x140000000ULL);
    wr32(f + oh + 32, 0x1000);
    wr32(f + oh + 36, 0x200);
    wr32(f + oh + 56, 0x2000);
    wr32(f + oh + 60, 0x200);
    wr16(f + oh + 68, 10);
    wr32(f + oh + 108, 16);
    memcpy(f + section, ".text", 5);
    wr32(f + section + 8, sizeof(code));
    wr32(f + section + 12, 0x1000);
    wr32(f + section + 16, 0x200);
    wr32(f + section + 20, 0x200);
    memcpy(f + 0x200, code, sizeof(code));
    test_file.size = 0x400;
    pe_size = test_file.size;
    test_file.protocol.Revision = 0x10000;
    test_file.protocol.Close = file_close;
    test_file.protocol.Read = file_read;
    test_file.protocol.GetInfo = file_get_info;
}

static void set_test_status(EFI_STATUS status)
{
    wr64(test_file.data + 0x202, status);
}

typedef struct __attribute__((packed)) {
    EFI_DEVICE_PATH vendor;
    EFI_GUID guid;
    EFI_DEVICE_PATH file;
    CHAR16 name[10];
    EFI_DEVICE_PATH end;
} boot_path_t;

static boot_path_t boot_path = {
    .vendor = { DP_HARDWARE, DP_HW_VENDOR, { 20, 0 } },
    .guid = GUID_PS4_CPIO,
    .file = { DP_MEDIA, DP_MEDIA_FILEPATH, { 24, 0 } },
    .name = u"\\test.efi",
    .end = { DP_END, DP_END_ENTIRE, { 4, 0 } }
};

static struct __attribute__((packed)) {
    EFI_DEVICE_PATH vendor;
    EFI_GUID guid;
    EFI_DEVICE_PATH end;
} volume_path = {
    .vendor = { DP_HARDWARE, DP_HW_VENDOR, { 20, 0 } },
    .guid = GUID_PS4_CPIO,
    .end = { DP_END, DP_END_ENTIRE, { 4, 0 } }
};

static EFI_STATUS set_boot(UINT16 number, UINT32 attrs, const void *options, UINTN option_size)
{
    CHAR16 name[9];
    UINT8 data[512];
    static const CHAR16 desc[] = u"unit";
    UINT32 flags = EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
                   EFI_VARIABLE_RUNTIME_ACCESS;
    UINTN off = 0;

    memcpy(name, u"Boot", 8);
    static const CHAR16 hex[] = u"0123456789ABCDEF";
    for (UINTN i = 0; i < 4; i++)
        name[7 - i] = hex[(number >> (i * 4)) & 0xF];
    name[8] = 0;
    memcpy(data + off, &attrs, 4); off += 4;
    UINT16 path_size = (UINT16)sizeof(boot_path);
    memcpy(data + off, &path_size, 2); off += 2;
    memcpy(data + off, desc, sizeof(desc)); off += sizeof(desc);
    memcpy(data + off, &boot_path, sizeof(boot_path)); off += sizeof(boot_path);
    if (option_size) {
        memcpy(data + off, options, option_size);
        off += option_size;
    }
    return g_rt.SetVariable(name, &global_guid, flags, off, data);
}

static void test_boot_variables(EFI_HANDLE self)
{
    static const CHAR16 opts[] = u"--test\0";
    static const UINT16 order[] = { 1, 2, 3 };
    UINT16 next = 1, current = 0;
    UINT32 attr = EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS |
                  EFI_VARIABLE_RUNTIME_ACCESS;
    UINTN size, attempts = 0;
    EFI_STATUS st;
    EFI_HANDLE image = NULL;
    EFI_LOADED_IMAGE_PROTOCOL *loaded = NULL;

    CHECK_ST(efi_load_image(FALSE, self, NULL, test_file.data, test_file.size, &image), EFI_SUCCESS);
    CHECK_ST(efi_handle_protocol(image, (EFI_GUID *)&gLoadedImageGuid, (void **)&loaded), EFI_SUCCESS);
    CHECK_ST(image_set_load_options(image, opts, sizeof(opts)), EFI_SUCCESS);
    CHECK(loaded && loaded->LoadOptions != opts && loaded->LoadOptionsSize == sizeof(opts));
    CHECK(loaded && !memcmp(loaded->LoadOptions, opts, sizeof(opts)));
    CHECK_ST(efi_unload_image(image), EFI_SUCCESS);
    CHECK_ST(set_boot(1, 1, opts, sizeof(opts)), EFI_SUCCESS);
    CHECK_ST(set_boot(2, 0, NULL, 0), EFI_SUCCESS);
    CHECK_ST(set_boot(3, 1, opts, sizeof(opts)), EFI_SUCCESS);
    CHECK_ST(g_rt.SetVariable((CHAR16 *)u"BootOrder", &global_guid, attr, sizeof(order), (void *)order),
             EFI_SUCCESS);
    CHECK_ST(g_rt.SetVariable((CHAR16 *)u"BootNext", &global_guid, attr, sizeof(next), &next), EFI_SUCCESS);
    CHECK_ST(bootmgr_run_variable_entries(self, &attempts), EFI_OUT_OF_RESOURCES);
    CHECK_EQ(attempts, 3);
    size = sizeof(next);
    CHECK_ST(g_rt.GetVariable((CHAR16 *)u"BootNext", &global_guid, NULL, &size, &next), EFI_NOT_FOUND);
    size = sizeof(current);
    CHECK_ST(g_rt.GetVariable((CHAR16 *)u"BootCurrent", &global_guid, NULL, &size, &current), EFI_SUCCESS);
    CHECK_EQ(current, 3);

    set_test_status(EFI_SUCCESS);
    CHECK_ST(g_rt.SetVariable((CHAR16 *)u"BootOrder", &global_guid, attr, sizeof(order),
                              (void *)order), EFI_SUCCESS);
    CHECK_ST(bootmgr_run_variable_entries(self, &attempts), EFI_SUCCESS);
    CHECK_EQ(attempts, 1);
    set_test_status(EFI_OUT_OF_RESOURCES);

    CHECK_ST(g_rt.SetVariable((CHAR16 *)u"BootOrder", &global_guid, attr, 0, NULL), EFI_SUCCESS);
    st = bootmgr_run_variable_entries(self, &attempts);
    CHECK_ST(st, EFI_NOT_STARTED);
    CHECK_EQ(attempts, 0);
    CHECK_ST(bootmgr_run_filesystem_fallback(self, "\\test.efi", opts, sizeof(opts), &attempts),
             EFI_OUT_OF_RESOURCES);
    CHECK_EQ(attempts, 1);

    UINT8 saved_length[2] = { boot_path.file.Length[0], boot_path.file.Length[1] };
    boot_path.file.Length[0] = 0xFF;
    boot_path.file.Length[1] = 0xFF;
    CHECK_ST(set_boot(4, 1, NULL, 0), EFI_SUCCESS);
    boot_path.file.Length[0] = saved_length[0];
    boot_path.file.Length[1] = saved_length[1];
    UINT16 malformed_order[] = { 4 };
    CHECK_ST(g_rt.SetVariable((CHAR16 *)u"BootOrder", &global_guid, attr, sizeof(malformed_order),
                              malformed_order), EFI_SUCCESS);
    CHECK_ST(bootmgr_run_variable_entries(self, &attempts), EFI_LOAD_ERROR);
    CHECK_EQ(attempts, 1);
}

int main(void)
{
    EFI_HANDLE self, volume = NULL;
    static const EFI_GUID dp_guid = GUID_DEVICE_PATH;
    setenv("UNIT_QUIET", "1", 1);
    bs_init();
    rt_init();
    build_pe();
    self = image_init_self();
    CHECK(self != NULL);
    fake_sfs.OpenVolume = open_volume;
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&volume,
        (EFI_GUID *)&gSfsGuid, &fake_sfs,
        (EFI_GUID *)&dp_guid, &volume_path.vendor, NULL), EFI_SUCCESS);
    CHECK_EQ(pe_size, 0x400);
    test_boot_variables(self);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(volume,
        (EFI_GUID *)&gSfsGuid, &fake_sfs,
        (EFI_GUID *)&dp_guid, &volume_path.vendor, NULL), EFI_SUCCESS);
    return unit_report();
}
