/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * bootmgr.c - volatile UEFI BootNext/BootOrder boot-manager entries.
 *
 * Variable persistence is deliberately outside this component. The existing
 * RAM variable store may create and update Boot#### entries for this boot, but
 * no PS4 NVRAM backend is claimed or accessed.
 */
#include "stub.h"

#define LOAD_OPTION_ACTIVE 0x00000001U
#define MAX_BOOT_VARIABLE  (16U << 10)
#define MAX_BOOT_ENTRIES   4096U
#define MAX_DEVICE_PATH    (1U << 20)

typedef struct {
    UINT32 attributes;
    UINT16 file_path_length;
    CHAR16 description[];
} __attribute__((packed)) boot_option_t;

static UINTN bounded_dp_size(const EFI_DEVICE_PATH *path, UINTN available)
{
    UINTN offset = 0;

    for (;;) {
        const EFI_DEVICE_PATH *node;
        UINTN length;
        if (available - offset < sizeof(EFI_DEVICE_PATH))
            return 0;
        node = (const EFI_DEVICE_PATH *)((const UINT8 *)path + offset);
        length = node->Length[0] | (UINTN)node->Length[1] << 8;
        if (length < sizeof(EFI_DEVICE_PATH) || length > available - offset)
            return 0;
        offset += length;
        if (node->Type == DP_END) {
            if (node->SubType != DP_END_ENTIRE || length != sizeof(EFI_DEVICE_PATH))
                return 0;
            return offset;
        }
    }
}

static EFI_STATUS get_variable(const CHAR16 *name, const EFI_GUID *guid, UINT32 *attributes,
                               void **buffer, UINTN *size)
{
    UINTN n = 0;
    EFI_STATUS st = g_rt.GetVariable((CHAR16 *)name, (EFI_GUID *)guid, attributes, &n, NULL);

    *buffer = NULL;
    *size = 0;
    if (st != EFI_BUFFER_TOO_SMALL)
        return st;
    if (!n || n > MAX_BOOT_VARIABLE)
        return EFI_LOAD_ERROR;
    st = mm_alloc_pool(EfiBootServicesData, n, buffer);
    if (EFI_ERROR(st))
        return st;
    st = g_rt.GetVariable((CHAR16 *)name, (EFI_GUID *)guid, attributes, &n, *buffer);
    if (EFI_ERROR(st)) {
        efi_free_pool(*buffer);
        *buffer = NULL;
        return st;
    }
    *size = n;
    return EFI_SUCCESS;
}

static void boot_name(CHAR16 name[9], UINT16 number)
{
    static const CHAR16 hex[] = u"0123456789ABCDEF";
    memcpy(name, u"Boot", 4 * sizeof(CHAR16));
    for (UINTN i = 0; i < 4; i++)
        name[7 - i] = hex[(number >> (i * 4)) & 0xF];
    name[8] = 0;
}

static EFI_STATUS set_boot_current(UINT16 number)
{
    static const EFI_GUID global = GUID_GLOBAL_VAR;
    CHAR16 name[] = u"BootCurrent";
    UINT32 attributes = EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS;
    return g_rt.SetVariable(name, (EFI_GUID *)&global, attributes, sizeof(number), &number);
}

static EFI_STATUS start_entry(EFI_HANDLE parent, UINT16 number)
{
    static const EFI_GUID global = GUID_GLOBAL_VAR;
    CHAR16 name[9];
    UINT32 attributes = 0;
    UINT8 *raw = NULL;
    UINTN size = 0, offset = 0, description_end = 0;
    EFI_DEVICE_PATH *device_path;
    EFI_HANDLE image = NULL;
    CHAR16 *exit_data = NULL;
    UINTN exit_size = 0;
    EFI_STATUS st, start;

    boot_name(name, number);
    st = get_variable(name, &global, &attributes, (void **)&raw, &size);
    if (EFI_ERROR(st))
        return st;
    if (size < sizeof(boot_option_t))
        st = EFI_LOAD_ERROR;
    if (!st) {
        boot_option_t *option = (boot_option_t *)raw;
        if (!(option->attributes & LOAD_OPTION_ACTIVE))
            st = EFI_NOT_READY;
        offset = sizeof(*option);
        while (offset + sizeof(CHAR16) <= size) {
            if (!*(CHAR16 *)(raw + offset)) {
                description_end = offset + sizeof(CHAR16);
                break;
            }
            offset += sizeof(CHAR16);
        }
        if (!description_end || option->file_path_length > size - description_end)
            st = EFI_LOAD_ERROR;
    }
    if (!st) {
        boot_option_t *option = (boot_option_t *)raw;
        device_path = (EFI_DEVICE_PATH *)(raw + description_end);
        /* FilePathList may hold more paths; only the first names the image. */
        if (!option->file_path_length || !bounded_dp_size(device_path, option->file_path_length))
            st = EFI_LOAD_ERROR;
        else {
            UINTN option_offset = description_end + option->file_path_length;
            BOOT_INFO("Boot%04x: %pW\n", number, (CHAR16 *)(raw + sizeof(boot_option_t)));
            st = efi_load_image(TRUE, parent, device_path, NULL, 0, &image);
            if (!EFI_ERROR(st))
                st = image_set_load_options(image, raw + option_offset, size - option_offset);
            if (!EFI_ERROR(st)) {
                set_boot_current(number);
                start = efi_start_image(image, &exit_size, &exit_data);
                st = start;
                if (g_bs_active) {
                    kprintf("\r\nBoot%04x returned: %s\n", number, st_str(start));
                    if (exit_data && exit_size)
                        kprintf("Exit data: %pW\n", exit_data);
                    if (exit_data)
                        efi_free_pool(exit_data);
                }
                if (g_bs_active)
                    storage_connect_all();
            } else if (image) {
                efi_unload_image(image);
            }
        }
    }
    efi_free_pool(raw);
    return st;
}

static EFI_STATUS consume_boot_next(UINT16 *number)
{
    static const EFI_GUID global = GUID_GLOBAL_VAR;
    CHAR16 name[] = u"BootNext";
    void *raw = NULL;
    UINTN size = 0;
    UINT32 attributes = 0;
    EFI_STATUS st = get_variable(name, &global, &attributes, &raw, &size);

    if (st == EFI_NOT_FOUND)
        return st;
    if (EFI_ERROR(st))
        return st;
    if (size != sizeof(*number)) {
        efi_free_pool(raw);
        return EFI_LOAD_ERROR;
    }
    memcpy(number, raw, sizeof(*number));
    efi_free_pool(raw);
    st = g_rt.SetVariable(name, (EFI_GUID *)&global, attributes, 0, NULL);
    return st;
}

static EFI_STATUS run_number(EFI_HANDLE parent, UINT16 number, UINTN *attempted)
{
    EFI_STATUS st = start_entry(parent, number);
    if (st != EFI_NOT_READY && st != EFI_NOT_FOUND) {
        (*attempted)++;
        return st;
    }
    if (st == EFI_NOT_READY) {
        DBG("Boot%04x: inactive\n", number);
    }
    return EFI_NOT_STARTED;
}

EFI_STATUS bootmgr_run_variable_entries(EFI_HANDLE parent, UINTN *attempted)
{
    static const EFI_GUID global = GUID_GLOBAL_VAR;
    void *raw = NULL;
    UINTN size = 0, count = 0;
    UINT32 attributes = 0;
    UINT16 next;
    EFI_STATUS st, last = EFI_NOT_STARTED;

    if (!attempted || !handle_valid(parent))
        return EFI_INVALID_PARAMETER;
    *attempted = 0;
    st = consume_boot_next(&next);
    if (!st) {
        last = run_number(parent, next, attempted);
        if (!EFI_ERROR(last))
            return EFI_SUCCESS;
    } else if (st != EFI_NOT_FOUND) {
        DBG("BootNext: %s\n", st_str(st));
    }
    st = get_variable(u"BootOrder", &global, &attributes, &raw, &size);
    if (EFI_ERROR(st)) {
        if (st != EFI_NOT_FOUND)
            DBG("BootOrder: %s\n", st_str(st));
        return *attempted ? last : EFI_NOT_STARTED;
    }
    if (size & 1 || size / 2 > MAX_BOOT_ENTRIES) {
        DBG("BootOrder: invalid size %lu\n", size);
        efi_free_pool(raw);
        return *attempted ? last : EFI_LOAD_ERROR;
    }
    count = size / 2;
    for (UINTN i = 0; i < count; i++) {
        UINT16 number;
        memcpy(&number, (UINT8 *)raw + i * 2, 2);
        last = run_number(parent, number, attempted);
        if (!g_bs_active || !EFI_ERROR(last))
            break;
    }
    efi_free_pool(raw);
    return *attempted ? last : EFI_NOT_STARTED;
}

static EFI_DEVICE_PATH *volume_file_path(EFI_HANDLE volume, const char *path)
{
    EFI_DEVICE_PATH *volume_path = NULL;
    UINTN volume_size, path_length = strlen(path), file_length = 4 + (path_length + 1) * 2;
    UINT8 *result;
    CHAR16 *name;

    if (!EFI_ERROR(efi_handle_protocol(volume, (EFI_GUID *)&gDevicePathGuid, (void **)&volume_path)) &&
        (volume_size = dp_size(volume_path)) >= 4) {
        volume_size -= 4;
    } else {
        return NULL;
    }
    if (file_length > 0xFFFF || volume_size > MAX_DEVICE_PATH - file_length - 4)
        return NULL;
    result = bs_alloc(volume_size + file_length + 4);
    if (!result)
        return NULL;
    memcpy(result, volume_path, volume_size);
    volume_path = (EFI_DEVICE_PATH *)(result + volume_size);
    volume_path->Type = DP_MEDIA;
    volume_path->SubType = DP_MEDIA_FILEPATH;
    volume_path->Length[0] = (UINT8)file_length;
    volume_path->Length[1] = (UINT8)(file_length >> 8);
    name = (CHAR16 *)(volume_path + 1);
    for (UINTN i = 0; i <= path_length; i++)
        name[i] = path[i] == '/' ? '\\' : (UINT8)path[i];
    volume_path = (EFI_DEVICE_PATH *)(result + volume_size + file_length);
    volume_path->Type = DP_END;
    volume_path->SubType = DP_END_ENTIRE;
    volume_path->Length[0] = 4;
    volume_path->Length[1] = 0;
    return (EFI_DEVICE_PATH *)result;
}

EFI_STATUS bootmgr_run_filesystem_fallback(EFI_HANDLE parent, const char *path,
                                           const void *load_options, UINTN load_options_size,
                                           UINTN *attempted)
{
    EFI_HANDLE *handles = NULL;
    UINTN count = 0;
    EFI_STATUS st, last = EFI_NOT_FOUND;

    if (!attempted || !path || !*path || !handle_valid(parent))
        return EFI_INVALID_PARAMETER;
    *attempted = 0;
    st = g_bs.LocateHandleBuffer(ByProtocol, (EFI_GUID *)&gSfsGuid, NULL, &count, &handles);
    if (EFI_ERROR(st))
        return st;
    for (UINTN i = 0; i < count; i++) {
        EFI_DEVICE_PATH *device_path;
        EFI_HANDLE image = NULL;
        CHAR16 *exit_data = NULL;
        UINTN exit_size = 0;

        if (handles[i] == g_vol_handle)
            continue;
        device_path = volume_file_path(handles[i], path);
        if (!device_path)
            continue;
        BOOT_INFO("Trying %s on filesystem handle %p\n", path, handles[i]);
        last = efi_load_image(TRUE, parent, device_path, NULL, 0, &image);
        if (!EFI_ERROR(last) && load_options_size)
            last = image_set_load_options(image, load_options, load_options_size);
        if (!EFI_ERROR(last)) {
            (*attempted)++;
            last = efi_start_image(image, &exit_size, &exit_data);
            if (exit_data)
                efi_free_pool(exit_data);
            if (g_bs_active)
                storage_connect_all();
        } else if (image) {
            efi_unload_image(image);
        }
        efi_free_pool(device_path);
        if (!g_bs_active || !EFI_ERROR(last))
            break;
    }
    efi_free_pool(handles);
    return *attempted ? last : EFI_NOT_FOUND;
}
