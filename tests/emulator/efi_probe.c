/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * UEFI interoperability probe: LoadedImage options + SFS enumeration and
 * read/write on the non-boot volume. Built without a C runtime.
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
#define EFIAPI __attribute__((ms_abi))
#define EFI_SUCCESS 0
#define EFI_FILE_READ 1
#define EFI_FILE_WRITE 2
#define EFI_FILE_CREATE 0x8000000000000000ULL

typedef struct { u32 data1; u16 data2, data3; u8 data4[8]; } guid_t;

typedef struct file file_t;
struct file {
    u64 revision;
    u64 (EFIAPI *open)(file_t *This, file_t **NewHandle, u16 *Name, u64 Mode, u64 Attributes);
    u64 (EFIAPI *close)(file_t *This);
    void *delete_;
    u64 (EFIAPI *read)(file_t *This, u64 *BufferSize, void *Buffer);
    u64 (EFIAPI *write)(file_t *This, u64 *BufferSize, void *Buffer);
};

typedef struct sfs {
    u64 revision;
    u64 (EFIAPI *open_volume)(struct sfs *This, file_t **Root);
} sfs_t;

typedef struct {
    u32 revision;
    void *parent, *system_table, *device, *file_path, *reserved;
    u32 load_options_size;
    u32 padding;
    void *load_options;
} loaded_image_t;

typedef struct con {
    void *reset;
    u64 (EFIAPI *output)(struct con *This, const u16 *String);
} con_t;

typedef struct {
    u8 header[24];
    void *through_alloc_pool[6];
    u64 (EFIAPI *free_pool)(void *Buffer);
    void *through_handle_protocol[9];
    u64 (EFIAPI *handle_protocol)(void *Handle, guid_t *Protocol, void **Interface);
    void *through_protocols_per_handle[19];
    u64 (EFIAPI *locate_handle_buffer)(u32 SearchType, guid_t *Protocol, void *SearchKey,
                                       u64 *Count, void ***Buffer);
} bs_t;

typedef struct {
    u8 header[24];
    void *vendor;
    u32 firmware_revision;
    u32 pad;
    void *console_in_handle, *console_in, *console_out_handle;
    con_t *console_out;
    void *stderr_handle, *stderr, *runtime_services;
    bs_t *boot_services;
} st_t;

_Static_assert(__builtin_offsetof(bs_t, handle_protocol) == 152, "BS HandleProtocol");
_Static_assert(__builtin_offsetof(bs_t, locate_handle_buffer) == 312, "BS LocateHandleBuffer");
_Static_assert(__builtin_offsetof(st_t, console_out) == 64, "ST ConOut");
_Static_assert(__builtin_offsetof(st_t, boot_services) == 96, "ST BootServices");

static const guid_t loaded_guid = {
    0x5B1B31A1, 0x9562, 0x11D2, { 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B }
};
static const guid_t sfs_guid = {
    0x964E5B22, 0x6459, 0x11D2, { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B }
};

static u64 bytes_equal(const void *a, const void *b, u64 n)
{
    const u8 *x = a, *y = b;
    for (u64 i = 0; i < n; i++)
        if (x[i] != y[i])
            return 0;
    return 1;
}

static u64 text_equal(const u16 *a, const u16 *b)
{
    while (*a && *a == *b)
        a++, b++;
    return !*a && !*b;
}

static u64 read_file(file_t *root, u16 *path, void *buffer, u64 *size)
{
    file_t *file = 0;
    u64 status = root->open(root, &file, path, EFI_FILE_READ, 0);
    if (status)
        return status;
    status = file->read(file, size, buffer);
    file->close(file);
    return status;
}

static u64 test_sfs(sfs_t *sfs, con_t *out)
{
    file_t *root = 0, *file = 0;
    u8 marker[16] = { 0 }, check[16] = { 0 };
    u64 size = sizeof(marker), status;
    static const u8 payload[] = "WRITE_OK";

    if (sfs->open_volume(sfs, &root))
        return 0;
    status = read_file(root, u"\\probe.txt", marker, &size);
    if (status || size != 3 || !bytes_equal(marker, "USB", 3)) {
        root->close(root);
        return 0;
    }
    out->output(out, u"generic EFI probe: USB FAT SFS found\r\n");
    status = root->open(root, &file, u"\\uefi-probe.txt",
                        EFI_FILE_READ | EFI_FILE_WRITE | EFI_FILE_CREATE, 0);
    if (status)
        return status;
    size = sizeof(payload) - 1;
    status = file->write(file, &size, (void *)payload);
    file->close(file);
    if (status || size != sizeof(payload) - 1) {
        root->close(root);
        return 1;
    }
    size = sizeof(check);
    status = read_file(root, u"\\uefi-probe.txt", check, &size);
    root->close(root);
    if (status || size != sizeof(payload) - 1 ||
        !bytes_equal(check, payload, sizeof(payload) - 1))
        return 1;
    out->output(out, u"generic EFI probe: USB FAT SFS write ok\r\n");
    return 2;
}

u64 EFIAPI efi_main(void *image, st_t *st);
u64 EFIAPI efi_main(void *image, st_t *st)
{
    loaded_image_t *loaded = 0;
    void **handles = 0;
    u64 count = 0;
    u64 status;
    static const u16 expected_options[] = u"qemu-probe";

    st->console_out->output(st->console_out, u"generic EFI probe: started\r\n");
    status = st->boot_services->handle_protocol(image, (guid_t *)&loaded_guid, (void **)&loaded);
    if (status || !loaded || loaded->load_options_size != sizeof(expected_options) ||
        !loaded->load_options ||
        !text_equal((const u16 *)loaded->load_options, expected_options)) {
        st->console_out->output(st->console_out, u"generic EFI probe: load options missing\r\n");
        return 1;
    }
    st->console_out->output(st->console_out, u"generic EFI probe: load options ok\r\n");
    if (st->boot_services->locate_handle_buffer(2, (guid_t *)&sfs_guid, 0, &count, &handles))
        return 1;
    for (u64 i = 0; i < count; i++) {
        sfs_t *sfs = 0;
        if (!st->boot_services->handle_protocol(handles[i], (guid_t *)&sfs_guid, (void **)&sfs) && sfs) {
            u64 result = test_sfs(sfs, st->console_out);
            if (result == 2) {
                st->boot_services->free_pool(handles);
                return 0;
            }
            if (result == 1) {
                st->boot_services->free_pool(handles);
                return 1;
            }
        }
    }
    st->boot_services->free_pool(handles);
    st->console_out->output(st->console_out, u"generic EFI probe: USB FAT SFS not found\r\n");
    return 1;
}
