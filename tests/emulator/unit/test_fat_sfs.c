/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: fat_sfs.c
/*
 * FAT12/16/32 UEFI filesystem read/write lifecycle over an in-memory disk.
 */
#include "shim.h"

typedef struct {
    UINT8 *data;
    UINT64 blocks;
    UINT32 block_size;
} disk_t;

static disk_t disk;
static UINT64 disk_reads, disk_writes;
static UINT64 write_budget = ~0ULL;   /* writes that succeed before the disk fails */
#ifdef UNIT_TEST
extern UINT64 fat_unit_chain_steps, fat_unit_fat_cache_misses;
#endif

static UINT16 rd16(const UINT8 *p) { return (UINT16)p[0] | (UINT16)p[1] << 8; }
static void wr16(UINT8 *p, UINT16 v) { p[0] = (UINT8)v; p[1] = (UINT8)(v >> 8); }
static void wr32(UINT8 *p, UINT32 v)
{
    p[0] = (UINT8)v;
    p[1] = (UINT8)(v >> 8);
    p[2] = (UINT8)(v >> 16);
    p[3] = (UINT8)(v >> 24);
}

static EFI_STATUS EFIAPI mem_reset(EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN Extended)
{
    (void)This;
    (void)Extended;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mem_blocks(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                    UINTN BufferSize, void *Buffer, BOOLEAN write)
{
    if (!This || MediaId != This->Media->MediaId || BufferSize % disk.block_size ||
        Lba > disk.blocks || BufferSize / disk.block_size > disk.blocks - Lba)
        return EFI_INVALID_PARAMETER;
    if (!Buffer && BufferSize)
        return EFI_INVALID_PARAMETER;
    if (write)
        memcpy(disk.data + Lba * disk.block_size, Buffer, BufferSize);
    else
        memcpy(Buffer, disk.data + Lba * disk.block_size, BufferSize);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mem_read(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                  UINTN BufferSize, void *Buffer)
{
    return mem_blocks(This, MediaId, Lba, BufferSize, Buffer, FALSE);
}

static EFI_STATUS EFIAPI mem_write(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                   UINTN BufferSize, void *Buffer)
{
    return mem_blocks(This, MediaId, Lba, BufferSize, Buffer, TRUE);
}

static EFI_STATUS EFIAPI mem_flush(EFI_BLOCK_IO_PROTOCOL *This)
{
    (void)This;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mem_disk(EFI_DISK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Offset,
                                  UINTN BufferSize, void *Buffer, BOOLEAN write)
{
    (void)This;
    (void)MediaId;
    if (Offset > disk.blocks * disk.block_size ||
        BufferSize > disk.blocks * disk.block_size - Offset)
        return EFI_INVALID_PARAMETER;
    if (write) {
        disk_writes++;
        if (!write_budget)
            return EFI_DEVICE_ERROR;
        if (write_budget != ~0ULL)
            write_budget--;
    } else {
        disk_reads++;
    }
    if (write)
        memcpy(disk.data + Offset, Buffer, BufferSize);
    else
        memcpy(Buffer, disk.data + Offset, BufferSize);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI mem_disk_read(EFI_DISK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Offset,
                                       UINTN BufferSize, void *Buffer)
{
    return mem_disk(This, MediaId, Offset, BufferSize, Buffer, FALSE);
}

static EFI_STATUS EFIAPI mem_disk_write(EFI_DISK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Offset,
                                        UINTN BufferSize, void *Buffer)
{
    return mem_disk(This, MediaId, Offset, BufferSize, Buffer, TRUE);
}

static EFI_BLOCK_IO_MEDIA media;
static EFI_BLOCK_IO_PROTOCOL block = {
    EFI_BLOCK_IO_PROTOCOL_REVISION, &media, mem_reset, mem_read, mem_write, mem_flush
};
static EFI_DISK_IO_PROTOCOL diskio = {
    EFI_DISK_IO_PROTOCOL_REVISION, mem_disk_read, mem_disk_write
};

static void build_fat16(void)
{
    const UINT32 sectors = 10000, bps = 512, reserved = 1, fats = 2, root_entries = 512;
    const UINT32 fat_sectors = 40, root_sectors = root_entries * 32 / bps;
    const UINT32 data_sector = reserved + fats * fat_sectors + root_sectors;
    UINT8 *vbr;

    disk.block_size = bps;
    disk.blocks = sectors;
    disk.data = calloc(sectors, bps);
    CHECK(disk.data != NULL);
    vbr = disk.data;
    vbr[0] = 0xEB;
    vbr[1] = 0x58;
    vbr[2] = 0x90;
    memcpy(vbr + 3, "PS4FAT16", 8);
    wr16(vbr + 11, bps);
    vbr[13] = 1;
    wr16(vbr + 14, reserved);
    vbr[16] = fats;
    wr16(vbr + 17, root_entries);
    wr16(vbr + 19, sectors);
    vbr[21] = 0xF8;
    wr16(vbr + 22, fat_sectors);
    vbr[38] = 0x29;
    memcpy(vbr + 43, "EFI TEST   ", 11);
    memcpy(vbr + 54, "FAT16   ", 8);
    vbr[510] = 0x55;
    vbr[511] = 0xAA;
    for (UINT32 i = 0; i < fats; i++) {
        UINT8 *fat = disk.data + (reserved + i * fat_sectors) * bps;
        wr16(fat, 0xFFF8);
        wr16(fat + 2, 0xFFFF);
        wr16(fat + 4, 0xFFFF);
        wr16(fat + 11 * 2, 12);
        wr16(fat + 12 * 2, 13);
        wr16(fat + 13 * 2, 0xFFFF);
    }
    UINT8 *root = disk.data + (reserved + fats * fat_sectors) * bps;
    memcpy(root, "HELLO   TXT", 11);
    root[11] = 0x20;
    wr16(root + 26, 2);
    wr32(root + 28, 5);
    memcpy(disk.data + (data_sector + 0) * bps, "world", 5);
    memcpy(root + 32, "SEQ     BIN", 11);
    root[32 + 11] = 0x20;
    wr16(root + 32 + 26, 11);
    wr32(root + 32 + 28, 3 * bps);
    for (UINT32 i = 0; i < 3; i++)
        memset(disk.data + (data_sector + 11 - 2 + i) * bps, (int)('A' + i), bps);
    media = (EFI_BLOCK_IO_MEDIA){
        .MediaId = 7, .RemovableMedia = TRUE, .MediaPresent = TRUE,
        .LogicalPartition = TRUE, .BlockSize = bps, .IoAlign = 1, .LastBlock = sectors - 1
    };
}

static void build_fat32(void)
{
    const UINT32 sectors = 70000, bps = 512, reserved = 32, fats = 2, fat_sectors = 600;
    const UINT32 data_sector = reserved + fats * fat_sectors;
    UINT8 *vbr;

    disk.block_size = bps;
    disk.blocks = sectors;
    disk.data = calloc(sectors, bps);
    CHECK(disk.data != NULL);
    vbr = disk.data;
    vbr[0] = 0xEB;
    vbr[1] = 0x58;
    vbr[2] = 0x90;
    memcpy(vbr + 3, "PS4FAT32", 8);
    wr16(vbr + 11, bps);
    vbr[13] = 1;
    wr16(vbr + 14, reserved);
    vbr[16] = fats;
    wr32(vbr + 32, sectors);
    wr32(vbr + 36, fat_sectors);
    wr32(vbr + 44, 2);
    vbr[66] = 0x29;
    memcpy(vbr + 71, "EFI TEST   ", 11);
    memcpy(vbr + 82, "FAT32   ", 8);
    vbr[510] = 0x55;
    vbr[511] = 0xAA;
    for (UINT32 i = 0; i < fats; i++) {
        UINT8 *fat = disk.data + (reserved + i * fat_sectors) * bps;
        wr32(fat, 0x0FFFFFF8);
        wr32(fat + 4, 0x0FFFFFFF);
        wr32(fat + 8, 0x0FFFFFFF);
        wr32(fat + 12, 0x0FFFFFFF);
    }
    UINT8 *root = disk.data + data_sector * bps;
    memcpy(root, "HELLO   TXT", 11);
    root[11] = 0x20;
    wr16(root + 26, 3);
    wr32(root + 28, 5);
    memcpy(root + bps, "world", 5);
    media = (EFI_BLOCK_IO_MEDIA){
        .MediaId = 7, .RemovableMedia = TRUE, .MediaPresent = TRUE,
        .LogicalPartition = TRUE, .BlockSize = bps, .IoAlign = 1, .LastBlock = sectors - 1
    };
}

static void build_fat12(void)
{
    const UINT32 sectors = 2048, bps = 512, reserved = 1, fats = 2, fat_sectors = 8;
    const UINT32 root_entries = 224, root_sectors = root_entries * 32 / bps;
    const UINT32 data_sector = reserved + fats * fat_sectors + root_sectors;
    UINT8 *vbr;

    disk.block_size = bps;
    disk.blocks = sectors;
    disk.data = calloc(sectors, bps);
    CHECK(disk.data != NULL);
    vbr = disk.data;
    vbr[0] = 0xEB;
    vbr[1] = 0x58;
    vbr[2] = 0x90;
    memcpy(vbr + 3, "PS4FAT12", 8);
    wr16(vbr + 11, bps);
    vbr[13] = 1;
    wr16(vbr + 14, reserved);
    vbr[16] = fats;
    wr16(vbr + 17, root_entries);
    wr16(vbr + 19, sectors);
    vbr[21] = 0xF8;
    wr16(vbr + 22, fat_sectors);
    vbr[38] = 0x29;
    memcpy(vbr + 43, "EFI TEST   ", 11);
    memcpy(vbr + 54, "FAT12   ", 8);
    vbr[510] = 0x55;
    vbr[511] = 0xAA;
    for (UINT32 i = 0; i < fats; i++) {
        UINT8 *fat = disk.data + (reserved + i * fat_sectors) * bps;
        fat[0] = 0xF8; fat[1] = 0xFF; fat[2] = 0xFF;
        fat[3] = 0xFF; fat[4] = 0x0F;
    }
    UINT8 *root = disk.data + (reserved + fats * fat_sectors) * bps;
    memcpy(root, "HELLO   TXT", 11);
    root[11] = 0x20;
    wr16(root + 26, 2);
    wr32(root + 28, 5);
    memcpy(disk.data + data_sector * bps, "world", 5);
    media = (EFI_BLOCK_IO_MEDIA){
        .MediaId = 7, .RemovableMedia = TRUE, .MediaPresent = TRUE,
        .LogicalPartition = TRUE, .BlockSize = bps, .IoAlign = 1, .LastBlock = sectors - 1
    };
}

static EFI_FILE_PROTOCOL *root_volume(EFI_HANDLE handle)
{
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *sfs;
    EFI_FILE_PROTOCOL *root = NULL;
    CHECK_ST(efi_handle_protocol(handle, (EFI_GUID *)&gSfsGuid, (void **)&sfs), EFI_SUCCESS);
    CHECK_ST(sfs->OpenVolume(sfs, &root), EFI_SUCCESS);
    return root;
}

static EFI_FILE_PROTOCOL *open_file(EFI_FILE_PROTOCOL *root, const CHAR16 *path, UINT64 mode,
                                    EFI_STATUS expected)
{
    EFI_FILE_PROTOCOL *file = NULL;
    CHECK_ST(root->Open(root, &file, (CHAR16 *)path, mode, 0), expected);
    return file;
}

static void read_equals(EFI_FILE_PROTOCOL *file, const char *expected)
{
    UINT8 buffer[128] = { 0 };
    UINTN size = sizeof(buffer);
    CHECK_ST(file->Read(file, &size, buffer), EFI_SUCCESS);
    CHECK_EQ(size, strlen(expected));
    CHECK(!memcmp(buffer, expected, size));
}

static void test_lifecycle(EFI_HANDLE handle)
{
    EFI_FILE_PROTOCOL *root = root_volume(handle), *file, *dir, *nested;
    UINT8 info[256];
    EFI_FILE_INFO *fi = (EFI_FILE_INFO *)info;
    UINTN size;
    UINT64 position;
    static const CHAR16 new_name[] = u"created-long-name.bin";
    static const CHAR16 rename_name[] = u"renamed.bin";
    static const CHAR16 first_name[] = u"first-slot.txt";
    static const CHAR16 long_name[] =
        u"one-hundred-thirty-character-directory-entry-name-that-crosses-the-allocated-FAT-cluster-boundary-with-one-very-long-file.bin";
    static const CHAR16 *const extra[] = {
        u"folder\\f01.bin", u"folder\\f02.bin", u"folder\\f03.bin", u"folder\\f04.bin",
        u"folder\\f05.bin", u"folder\\f06.bin", u"folder\\f07.bin", u"folder\\f08.bin",
        u"folder\\f09.bin", u"folder\\f10.bin", u"folder\\f11.bin", u"folder\\f12.bin",
        u"folder\\f13.bin", u"folder\\f14.bin"
    };

    CHECK(root != NULL);
    file = open_file(root, u"\\HELLO.TXT", EFI_FILE_MODE_READ, EFI_SUCCESS);
    read_equals(file, "world");
    CHECK_ST(file->Close(file), EFI_SUCCESS);
    file = open_file(root, u"\\HELLO.TXT", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, EFI_SUCCESS);
    memset(info, 0, sizeof(info));
    fi->Size = offsetof(EFI_FILE_INFO, FileName) + ARRAY_SIZE(first_name) * sizeof(CHAR16);
    fi->FileSize = 5;
    fi->Attribute = 0x20;
    memcpy(fi->FileName, first_name, ARRAY_SIZE(first_name) * sizeof(CHAR16));
    CHECK_ST(file->SetInfo(file, (EFI_GUID *)&gFileInfoGuid, fi->Size, fi), EFI_SUCCESS);
    CHECK_ST(file->Close(file), EFI_SUCCESS);
    file = open_file(root, first_name, EFI_FILE_MODE_READ, EFI_SUCCESS);
    read_equals(file, "world");
    CHECK_ST(file->Close(file), EFI_SUCCESS);

    file = open_file(root, new_name, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                     EFI_SUCCESS);
    size = 5;
    CHECK_ST(file->Write(file, &size, "first"), EFI_SUCCESS);
    CHECK_EQ(size, 5);
    CHECK_ST(file->SetPosition(file, 0), EFI_SUCCESS);
    read_equals(file, "first");
    CHECK_ST(file->SetPosition(file, ~0ULL), EFI_SUCCESS);
    CHECK_ST(file->GetPosition(file, &position), EFI_SUCCESS);
    CHECK_EQ(position, 5);

    memset(info, 0, sizeof(info));
    fi->Size = offsetof(EFI_FILE_INFO, FileName) + (ARRAY_SIZE(rename_name) - 1 + 1) * sizeof(CHAR16);
    fi->FileSize = 11;
    fi->Attribute = 0x20;
    memcpy(fi->FileName, rename_name, ARRAY_SIZE(rename_name) * sizeof(CHAR16));
    CHECK_ST(file->SetInfo(file, (EFI_GUID *)&gFileInfoGuid, fi->Size, fi), EFI_SUCCESS);
    CHECK_ST(file->SetPosition(file, 5), EFI_SUCCESS);
    size = 6;
    CHECK_ST(file->Write(file, &size, "second"), EFI_SUCCESS);
    CHECK_EQ(size, 6);
    CHECK_ST(file->Flush(file), EFI_SUCCESS);
    CHECK_ST(file->Close(file), EFI_SUCCESS);

    file = open_file(root, rename_name, EFI_FILE_MODE_READ, EFI_SUCCESS);
    read_equals(file, "firstsecond");
    CHECK_ST(file->Close(file), EFI_SUCCESS);
    CHECK(open_file(root, new_name, EFI_FILE_MODE_READ, EFI_NOT_FOUND) == NULL);
    file = open_file(root, first_name, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, EFI_SUCCESS);
    memset(info, 0, sizeof(info));
    fi->Size = offsetof(EFI_FILE_INFO, FileName) + ARRAY_SIZE(rename_name) * sizeof(CHAR16);
    fi->FileSize = 1;
    fi->Attribute = EFI_FILE_DIRECTORY;
    memcpy(fi->FileName, rename_name, sizeof(rename_name));
    CHECK_ST(file->SetInfo(file, (EFI_GUID *)&gFileInfoGuid, fi->Size, fi), EFI_INVALID_PARAMETER);
    fi->Attribute = 0x20;
    CHECK_ST(file->SetInfo(file, (EFI_GUID *)&gFileInfoGuid, fi->Size, fi), EFI_ALREADY_STARTED);
    fi->FileName[0] = '.';
    fi->FileName[1] = '.';
    fi->FileName[2] = 0;
    fi->Size = offsetof(EFI_FILE_INFO, FileName) + 3 * sizeof(CHAR16);
    CHECK_ST(file->SetInfo(file, (EFI_GUID *)&gFileInfoGuid, fi->Size, fi), EFI_INVALID_PARAMETER);
    CHECK_ST(file->Close(file), EFI_SUCCESS);
    file = open_file(root, first_name, EFI_FILE_MODE_READ, EFI_SUCCESS);
    read_equals(file, "world");
    CHECK_ST(file->Close(file), EFI_SUCCESS);

    dir = NULL;
    CHECK_ST(root->Open(root, &dir, (CHAR16 *)u"bad:name",
                        EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0),
             EFI_INVALID_PARAMETER);
    CHECK_ST(root->Open(root, &dir, (CHAR16 *)u"folder",
                        EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                        EFI_FILE_DIRECTORY), EFI_SUCCESS);
    CHECK_ST(dir->Close(dir), EFI_SUCCESS);
    dir = NULL;
    CHECK_ST(root->Open(root, &dir, (CHAR16 *)u"folder2",
                        EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                        EFI_FILE_DIRECTORY), EFI_SUCCESS);
    CHECK_ST(dir->Close(dir), EFI_SUCCESS);
    dir = NULL;
    CHECK_ST(root->Open(root, &dir, (CHAR16 *)u"slashdir\\",
                        EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0),
             EFI_SUCCESS);
    CHECK_ST(dir->Close(dir), EFI_SUCCESS);
    dir = open_file(root, u"slashdir", EFI_FILE_MODE_READ, EFI_SUCCESS);
    CHECK(dir != NULL);
    CHECK_ST(dir->Close(dir), EFI_SUCCESS);

    nested = NULL;
    CHECK_ST(root->Open(root, &nested, (CHAR16 *)u"folder\\child.bin",
                       EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0), EFI_SUCCESS);
    CHECK_ST(nested->Close(nested), EFI_SUCCESS);
    for (UINTN i = 0; i < 5; i++) {
        nested = open_file(root, extra[i],
                           EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                           EFI_SUCCESS);
        CHECK_ST(nested->Close(nested), EFI_SUCCESS);
    }
    nested = NULL;
    EFI_FILE_PROTOCOL *long_file = NULL;
    dir = open_file(root, u"folder", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, EFI_SUCCESS);
    CHECK_ST(dir->Open(dir, &long_file, (CHAR16 *)long_name,
                       EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0),
             EFI_SUCCESS);
    CHECK_ST(long_file->Close(long_file), EFI_SUCCESS);
    CHECK_ST(dir->Close(dir), EFI_SUCCESS);
    for (UINTN i = 5; i < ARRAY_SIZE(extra); i++) {
        nested = open_file(root, extra[i],
                           EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                           EFI_SUCCESS);
        CHECK_ST(nested->Close(nested), EFI_SUCCESS);
    }

    size = sizeof(info);
    CHECK_ST(root->GetInfo(root, (EFI_GUID *)&gFsInfoGuid, &size, info), EFI_SUCCESS);
    CHECK(!((EFI_FILE_SYSTEM_INFO *)info)->ReadOnly);
    CHECK(((EFI_FILE_SYSTEM_INFO *)info)->FreeSpace > 0);

    CHECK_ST(fat_sfs_uninstall(handle), EFI_ACCESS_DENIED);
    dir = open_file(root, u"folder", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, EFI_SUCCESS);
    CHECK_ST(dir->Delete(dir), EFI_WARN_DELETE_FAILURE);
    nested = open_file(root, u"folder\\child.bin", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
                       EFI_SUCCESS);
    CHECK_ST(nested->Delete(nested), EFI_SUCCESS);
    for (UINTN i = 0; i < ARRAY_SIZE(extra); i++) {
        nested = open_file(root, extra[i], EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, EFI_SUCCESS);
        CHECK_ST(nested->Delete(nested), EFI_SUCCESS);
    }
    dir = open_file(root, u"folder", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, EFI_SUCCESS);
    long_file = open_file(dir, long_name, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, EFI_SUCCESS);
    CHECK_ST(long_file->Delete(long_file), EFI_SUCCESS);
    CHECK_ST(dir->Close(dir), EFI_SUCCESS);
    dir = open_file(root, u"folder", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, EFI_SUCCESS);
    CHECK_ST(dir->Delete(dir), EFI_SUCCESS);
    CHECK_ST(root->Close(root), EFI_SUCCESS);
}

static void test_cached_io(EFI_HANDLE handle)
{
    EFI_FILE_PROTOCOL *root = root_volume(handle), *file;
    UINT8 buffer[37];
    UINT64 position = 0;
    UINTN n;
    UINT8 info_buf[256];
    EFI_FILE_SYSTEM_INFO *info = (EFI_FILE_SYSTEM_INFO *)info_buf;
    UINTN info_size = sizeof(info_buf);

    fat_unit_chain_steps = 0;
    fat_unit_fat_cache_misses = 0;
    CHECK_ST(root->GetInfo(root, (EFI_GUID *)&gFsInfoGuid, &info_size, info), EFI_SUCCESS);
    CHECK(fat_unit_fat_cache_misses <= 2);
    file = open_file(root, u"SEQ.BIN", EFI_FILE_MODE_READ, EFI_SUCCESS);
    fat_unit_chain_steps = 0;
    if (file) {
        while (position < 3 * disk.block_size) {
            UINTN wanted = MIN((UINTN)sizeof(buffer), 3 * disk.block_size - position);
            n = wanted;
            CHECK_ST(file->Read(file, &n, buffer), EFI_SUCCESS);
            CHECK_EQ(n, wanted);
            for (UINTN i = 0; i < n; i++)
                CHECK_EQ(buffer[i], 'A' + (position + i) / disk.block_size);
            position += n;
        }
        CHECK(fat_unit_chain_steps <= 2);
        CHECK_ST(file->Close(file), EFI_SUCCESS);
    }
    CHECK_ST(root->Close(root), EFI_SUCCESS);
}

static void test_read(EFI_HANDLE handle)
{
    EFI_FILE_PROTOCOL *root = root_volume(handle);
    EFI_FILE_PROTOCOL *file = open_file(root, u"\\HELLO.TXT", EFI_FILE_MODE_READ, EFI_SUCCESS);
    CHECK(file != NULL);
    if (file) {
        read_equals(file, "world");
        CHECK_ST(file->Close(file), EFI_SUCCESS);
    }
    CHECK_ST(root->Close(root), EFI_SUCCESS);
}

static void test_short_fat_rejected(EFI_HANDLE handle)
{
    build_fat16();
    wr16(disk.data + 22, 1);
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_NOT_FOUND);
    free(disk.data);
    build_fat32();
    wr32(disk.data + 36, 1);
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_NOT_FOUND);
    free(disk.data);
    build_fat12();
    wr16(disk.data + 22, 1);
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_NOT_FOUND);
    free(disk.data);
}

static void test_partial_growth_rollback(EFI_HANDLE handle)
{
    const UINT32 reserved = 1, fat_sectors = 40, fats = 2, bps = 512;
    UINT64 clusters;
    EFI_FILE_PROTOCOL *root, *file;
    UINT8 data[3 * 512] = { 0 };
    UINTN size = sizeof(data);

    build_fat16();
    clusters = (disk.blocks - (reserved + fats * fat_sectors + 32));
    for (UINT32 fat = 0; fat < fats; fat++) {
        UINT8 *table = disk.data + (reserved + fat * fat_sectors) * bps;
        for (UINT32 cluster = 2; cluster <= clusters + 1; cluster++)
            wr16(table + cluster * 2, 0xFFFF);
        wr16(table, 0xFFF8);
        wr16(table + 2, 0xFFFF);
        wr16(table + 2 * 11, 12);
        wr16(table + 2 * 12, 13);
        wr16(table + 2 * 13, 0xFFFF);
        wr16(table + 2 * 100, 0);
        wr16(table + 2 * 101, 0);
    }
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    root = root_volume(handle);
    file = open_file(root, u"almost.bin",
                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                     EFI_SUCCESS);
    CHECK_ST(file->Write(file, &size, data), EFI_VOLUME_FULL);
    for (UINT32 fat = 0; fat < fats; fat++) {
        UINT8 *table = disk.data + (reserved + fat * fat_sectors) * bps;
        CHECK_EQ(rd16(table + 2 * 100), 0);
        CHECK_EQ(rd16(table + 2 * 101), 0);
    }
    CHECK_ST(file->Close(file), EFI_SUCCESS);
    CHECK_ST(root->Close(root), EFI_SUCCESS);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
}

#define FILE_RW  (EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE)
#define FILE_RWC (FILE_RW | EFI_FILE_MODE_CREATE)
#define FAT16_FAT(copy)     (disk.data + (1 + (copy) * 40) * 512)
#define FAT16_ROOT          (disk.data + 81 * 512)
#define FAT16_CLUSTER(c)    (disk.data + (113 + (UINT64)(c) - 2) * 512)
#define FAT32_CLUSTER(c)    (disk.data + (1232 + (UINT64)(c) - 2) * 512)
#define FAT16_CLUSTERS      9889U    /* clusters 2..9888 */

/* Live root entries must own allocated, unshared chains that hold their size. */
static void check_fat16_disk(void)
{
    static UINT8 owner[FAT16_CLUSTERS];
    memset(owner, 0, sizeof(owner));
    for (UINT32 i = 0; i < 512; i++) {
        const UINT8 *e = FAT16_ROOT + i * 32;
        UINT32 c = rd16(e + 26), size = rd16(e + 28) | (UINT32)rd16(e + 30) << 16;
        UINT64 bytes = 0;
        if (!e[0])
            break;
        if (e[0] == 0xE5 || e[11] == 0x0F)
            continue;
        while (c) {
            UINT32 next;
            CHECK(c >= 2 && c < FAT16_CLUSTERS && !owner[c]);
            if (c < 2 || c >= FAT16_CLUSTERS || owner[c])
                break;
            owner[c] = 1;
            bytes += 512;
            next = rd16(FAT16_FAT(0) + c * 2);
            c = next >= 0xFFF8 ? 0 : next ? next : 1;
        }
        CHECK(bytes >= size);
    }
}

static UINT32 fat16_used(void)
{
    UINT32 used = 0;
    for (UINT32 c = 2; c < FAT16_CLUSTERS; c++)
        used += rd16(FAT16_FAT(0) + c * 2) != 0;
    return used;
}

static EFI_STATUS resize_file(EFI_FILE_PROTOCOL *file, UINT64 bytes)
{
    UINT8 raw[256];
    EFI_FILE_INFO *info = (EFI_FILE_INFO *)raw;
    UINTN size = sizeof(raw);
    CHECK_ST(file->GetInfo(file, (EFI_GUID *)&gFileInfoGuid, &size, info), EFI_SUCCESS);
    info->FileSize = bytes;
    return file->SetInfo(file, (EFI_GUID *)&gFileInfoGuid, size, info);
}

/* The disk stops accepting writes after every possible number of them. */
static void test_write_failures(EFI_HANDLE handle)
{
    static UINT8 data[5 * 512];
    for (UINT32 op = 0; op < 10; op++) {
        /* The chain is contiguous, or crosses the 16 KiB FAT windows. */
        BOOLEAN spread = op >= 5;
        EFI_STATUS st = EFI_DEVICE_ERROR;
        for (UINT64 budget = 0; EFI_ERROR(st) && budget < 200; budget++) {
            EFI_FILE_PROTOCOL *root, *file = NULL;
            UINTN size = sizeof(data);
            UINT32 before;
            build_fat16();
            for (UINT32 fat = 0; spread && fat < 2; fat++) {
                for (UINT32 c = 14; c < 8190; c++)
                    wr16(FAT16_FAT(fat) + c * 2, 0xFFFF);
                wr16(FAT16_FAT(fat) + 11 * 2, 9000);
                wr16(FAT16_FAT(fat) + 9000 * 2, 13);
                wr16(FAT16_FAT(fat) + 12 * 2, 0);
            }
            before = fat16_used();
            CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
            root = root_volume(handle);
            file = open_file(root, u"SEQ.BIN", FILE_RW, EFI_SUCCESS);
            write_budget = budget;
            if (op % 5 == 0) {
                st = file->Delete(file);
                file = NULL;
            } else if (op % 5 == 4) {
                EFI_FILE_PROTOCOL *dir = NULL;
                st = root->Open(root, &dir, (CHAR16 *)u"new-directory", FILE_RWC, EFI_FILE_DIRECTORY);
                if (dir)
                    dir->Close(dir);
            } else if (op % 5 == 3) {
                st = file->SetPosition(file, 3 * 512);
                if (!EFI_ERROR(st))
                    st = file->Write(file, &size, data);
            } else {
                st = resize_file(file, op % 5 == 1 ? 0 : 512);
            }
            write_budget = ~0ULL;
            check_fat16_disk();
            if (file)
                CHECK_ST(file->Close(file), EFI_SUCCESS);
            CHECK_ST(root->Close(root), EFI_SUCCESS);
            CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
            if (!EFI_ERROR(st)) {
                static const INT32 change[] = { -3, -3, -2, 5, 1 };
                CHECK_EQ(fat16_used(), before + change[op % 5]);
                CHECK(!memcmp(FAT16_FAT(0), FAT16_FAT(1), 40 * 512));
            }
            free(disk.data);
        }
        CHECK_ST(st, EFI_SUCCESS);
    }
}

/* A damaged chain must not leave a live entry on freed clusters. */
static void test_delete_damaged(EFI_HANDLE handle)
{
    EFI_FILE_PROTOCOL *root, *file;

    build_fat16();
    for (UINT32 fat = 0; fat < 2; fat++)
        wr16(FAT16_FAT(fat) + 12 * 2, 0xFFF7);
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    root = root_volume(handle);
    file = open_file(root, u"SEQ.BIN", FILE_RW, EFI_SUCCESS);
    CHECK_ST(file->Delete(file), EFI_VOLUME_CORRUPTED);
    CHECK_EQ(FAT16_ROOT[32], 0xE5);
    open_file(root, u"SEQ.BIN", EFI_FILE_MODE_READ, EFI_NOT_FOUND);
    CHECK_ST(root->Close(root), EFI_SUCCESS);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
}

static void write_text(EFI_FILE_PROTOCOL *file, const char *text)
{
    UINTN size = strlen(text);
    CHECK_ST(file->Write(file, &size, (void *)text), EFI_SUCCESS);
    CHECK_EQ(size, strlen(text));
}

/* All handles of a file see one size, chain and directory slot. */
static void test_shared_handles(EFI_HANDLE handle)
{
    static const CHAR16 new_name[] = u"a-much-longer-name.txt";
    EFI_FILE_PROTOCOL *root, *a, *b, *c, *dir, *up;
    UINT8 raw[256] = { 0 };
    EFI_FILE_INFO *info = (EFI_FILE_INFO *)raw;
    UINT32 used;

    build_fat16();
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    root = root_volume(handle);
    used = fat16_used();

    /* Both start empty: only one chain may be allocated. */
    a = open_file(root, u"log.txt", FILE_RWC, EFI_SUCCESS);
    b = open_file(root, u"LOG.TXT", FILE_RW, EFI_SUCCESS);
    write_text(a, "AAAAA");
    write_text(b, "BBB");
    CHECK_EQ(fat16_used(), used + 1);
    CHECK_ST(a->SetPosition(a, 0), EFI_SUCCESS);
    read_equals(a, "BBBAA");

    /* Rename through one handle, then grow through the other. */
    info->Size = offsetof(EFI_FILE_INFO, FileName) + sizeof(new_name);
    info->FileSize = 5;
    info->Attribute = 0x20;
    memcpy(info->FileName, new_name, sizeof(new_name));
    CHECK_ST(a->SetInfo(a, (EFI_GUID *)&gFileInfoGuid, info->Size, info), EFI_SUCCESS);
    c = open_file(root, u"other", FILE_RWC, EFI_SUCCESS);    /* may reuse the old slots */
    write_text(c, "other data");
    CHECK_ST(b->SetPosition(b, 5), EFI_SUCCESS);
    write_text(b, "CC");
    CHECK_ST(b->SetPosition(b, 0), EFI_SUCCESS);
    read_equals(b, "BBBAACC");

    /* Delete while open elsewhere closes the handle and keeps the file. */
    CHECK_ST(a->Delete(a), EFI_WARN_DELETE_FAILURE);
    CHECK_ST(b->SetPosition(b, 0), EFI_SUCCESS);
    read_equals(b, "BBBAACC");

    /* Truncate through one handle: the other may not keep the freed clusters. */
    a = open_file(root, new_name, FILE_RW, EFI_SUCCESS);
    CHECK_ST(resize_file(a, 0), EFI_SUCCESS);
    CHECK_ST(c->SetPosition(c, 0), EFI_SUCCESS);
    CHECK_ST(resize_file(c, 2000), EFI_SUCCESS);
    CHECK_ST(b->SetPosition(b, 0), EFI_SUCCESS);
    write_text(b, "EVIL");
    CHECK_ST(resize_file(c, 10), EFI_SUCCESS);
    read_equals(c, "other data");
    CHECK_ST(a->Close(a), EFI_SUCCESS);
    CHECK_ST(b->Delete(b), EFI_SUCCESS);
    open_file(root, new_name, EFI_FILE_MODE_READ, EFI_NOT_FOUND);
    CHECK_ST(c->Close(c), EFI_SUCCESS);

    /* "..", from inside, is the same directory as its name in the parent. */
    dir = NULL;
    CHECK_ST(root->Open(root, &dir, (CHAR16 *)u"one", FILE_RWC, EFI_FILE_DIRECTORY), EFI_SUCCESS);
    CHECK_ST(root->Open(root, &a, (CHAR16 *)u"one\\two", FILE_RWC, EFI_FILE_DIRECTORY), EFI_SUCCESS);
    up = open_file(a, u"..", FILE_RW, EFI_SUCCESS);
    CHECK_ST(a->Delete(a), EFI_SUCCESS);
    CHECK_ST(dir->Delete(dir), EFI_WARN_DELETE_FAILURE);
    CHECK_ST(up->Delete(up), EFI_SUCCESS);
    open_file(root, u"one", EFI_FILE_MODE_READ, EFI_NOT_FOUND);

    a = open_file(root, u"\\", FILE_RW, EFI_SUCCESS);
    CHECK_ST(a->SetInfo(a, (EFI_GUID *)&gFileInfoGuid, info->Size, info), EFI_ACCESS_DENIED);
    CHECK_ST(a->Close(a), EFI_SUCCESS);
    check_fat16_disk();
    CHECK_ST(root->Close(root), EFI_SUCCESS);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
}

/* Slots behind the end marker hold garbage: new entries must stay reachable
 * and the garbage must stay hidden. */
static void test_end_marker(EFI_HANDLE handle)
{
    static const CHAR16 *const names[] = { u"new.txt", u"a-name-of-several-slots-more.txt", u"x" };
    static CHAR16 longest[256];
    EFI_FILE_PROTOCOL *root, *dir = NULL, *file;
    UINT8 raw[1024];
    UINTN size, count = 0;

    build_fat16();
    for (UINT32 i = 3; i < 512; i++) {
        memset(FAT16_ROOT + i * 32, 'Z', 32);
        FAT16_ROOT[i * 32 + 11] = 0x20;
    }
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    root = root_volume(handle);
    for (UINTN i = 0; i < ARRAY_SIZE(names); i++) {
        file = open_file(root, names[i], FILE_RWC, EFI_SUCCESS);
        write_text(file, "abc");
        CHECK_ST(file->Close(file), EFI_SUCCESS);
        file = open_file(root, names[i], EFI_FILE_MODE_READ, EFI_SUCCESS);
        read_equals(file, "abc");
        CHECK_ST(file->Close(file), EFI_SUCCESS);
    }
    CHECK_ST(root->SetPosition(root, 0), EFI_SUCCESS);
    for (;;) {
        size = sizeof(raw);
        CHECK_ST(root->Read(root, &size, raw), EFI_SUCCESS);
        if (!size)
            break;
        count++;
    }
    CHECK_EQ(count, 2 + ARRAY_SIZE(names));

    /* 21 slots need two more 16-slot clusters. */
    for (UINTN i = 0; i < 255; i++)
        longest[i] = u'n';
    CHECK_ST(root->Open(root, &dir, (CHAR16 *)u"d", FILE_RWC, EFI_FILE_DIRECTORY), EFI_SUCCESS);
    for (UINTN i = 0; i < 2; i++) {
        longest[0] = (CHAR16)(u'a' + i);
        file = open_file(dir, longest, FILE_RWC, EFI_SUCCESS);
        CHECK_ST(file->Close(file), EFI_SUCCESS);
        file = open_file(dir, longest, EFI_FILE_MODE_READ, EFI_SUCCESS);
        CHECK_ST(file->Close(file), EFI_SUCCESS);
    }
    CHECK_ST(dir->Close(dir), EFI_SUCCESS);
    CHECK_ST(root->Close(root), EFI_SUCCESS);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
}

static UINT8 pattern(UINT64 i) { return (UINT8)(i * 7 + i / 512); }

/* Contiguous clusters use one transfer; fragments, offsets and errors stay right. */
static void test_merged_io(EFI_HANDLE handle)
{
    static UINT8 out[64 * 512], in[64 * 512];
    EFI_FILE_PROTOCOL *root, *file;
    UINTN size = sizeof(out);

    build_fat16();
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    root = root_volume(handle);
    for (UINTN i = 0; i < sizeof(out); i++)
        out[i] = pattern(i);
    /* Clusters 3..10 and 14..69: two runs around SEQ.BIN. */
    file = open_file(root, u"big.bin", FILE_RWC, EFI_SUCCESS);
    CHECK_ST(file->Write(file, &size, out), EFI_SUCCESS);
    CHECK_EQ(size, sizeof(out));
    CHECK_EQ(rd16(FAT16_FAT(0) + 10 * 2), 14);
    CHECK_ST(file->SetPosition(file, 0), EFI_SUCCESS);
    disk_reads = 0;
    CHECK_ST(file->Read(file, &size, in), EFI_SUCCESS);
    CHECK_EQ(disk_reads, 2);
    CHECK_EQ(size, sizeof(in));
    CHECK(!memcmp(in, out, sizeof(in)));

    for (UINT64 at = 0; at < sizeof(out); at += 777) {
        UINT64 back = (at * 13) % sizeof(out);
        size = 5000;
        CHECK_ST(file->SetPosition(file, back), EFI_SUCCESS);
        CHECK_ST(file->Read(file, &size, in), EFI_SUCCESS);
        CHECK_EQ(size, MIN((UINT64)5000, sizeof(out) - back));
        CHECK(!memcmp(in, out + back, size));
        CHECK_ST(file->SetPosition(file, back), EFI_SUCCESS);
        CHECK_ST(file->Write(file, &size, out + back), EFI_SUCCESS);
    }
    CHECK(!memcmp(FAT16_CLUSTER(3), out, 8 * 512));
    CHECK(!memcmp(FAT16_CLUSTER(14), out + 8 * 512, 56 * 512));

    /* Appending does not walk the chain from its start. */
    fat_unit_chain_steps = 0;
    CHECK_ST(file->SetPosition(file, ~0ULL), EFI_SUCCESS);
    for (UINTN i = 0; i < 64; i++) {
        size = 512;
        CHECK_ST(file->Write(file, &size, out + i * 512), EFI_SUCCESS);
    }
    CHECK(fat_unit_chain_steps <= 2 * 64);

    /* An error in the second run reports the bytes of the first one. */
    CHECK_ST(file->SetPosition(file, 0), EFI_SUCCESS);
    size = sizeof(out);
    for (write_budget = 0; write_budget < 8; ) {
        UINT64 budget = write_budget;
        EFI_STATUS st = file->Write(file, &size, out);
        if (!EFI_ERROR(st))
            break;
        CHECK(size == 0 || size == 8 * 512);
        CHECK_ST(file->SetPosition(file, 0), EFI_SUCCESS);
        size = sizeof(out);
        write_budget = budget + 1;
    }
    write_budget = ~0ULL;
    CHECK_EQ(size, sizeof(out));
    CHECK_ST(file->Close(file), EFI_SUCCESS);
    CHECK_ST(root->Close(root), EFI_SUCCESS);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
}

/* FAT changes are written in runs of sectors, once per copy. */
static void test_fat_batching(EFI_HANDLE handle)
{
    static UINT8 data[5000 * 512];
    for (UINT32 bits = 12; bits; bits = bits == 12 ? 16 : bits == 16 ? 32 : 0) {
        EFI_FILE_PROTOCOL *root, *file;
        UINTN size = bits == 12 ? 1500 * 512 : sizeof(data);
        UINT32 reserved = 1, fat_bytes;
        UINT8 *before;

        if (bits == 12) {
            build_fat12();
            fat_bytes = 8 * 512;
        } else if (bits == 16) {
            build_fat16();
            fat_bytes = 40 * 512;
        } else {
            build_fat32();
            reserved = 32;
            fat_bytes = 600 * 512;
        }
        for (UINTN i = 0; i < size; i++)
            data[i] = pattern(i);
        before = malloc(fat_bytes);
        memcpy(before, disk.data + reserved * 512, fat_bytes);
        CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
        root = root_volume(handle);
        file = open_file(root, u"big.bin", FILE_RWC, EFI_SUCCESS);
        disk_writes = 0;
        CHECK_ST(file->Write(file, &size, data), EFI_SUCCESS);
        CHECK(disk_writes <= 16);
        CHECK_EQ(memcmp(disk.data + reserved * 512, disk.data + reserved * 512 + fat_bytes, fat_bytes), 0);
        CHECK(memcmp(disk.data + reserved * 512, before, fat_bytes));
        CHECK_ST(file->Close(file), EFI_SUCCESS);
        CHECK_ST(root->Close(root), EFI_SUCCESS);
        CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);

        /* A new mount reads it back from the disk. */
        CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
        root = root_volume(handle);
        file = open_file(root, u"big.bin", FILE_RW, EFI_SUCCESS);
        memset(data, 0, sizeof(data));
        CHECK_ST(file->Read(file, &size, data), EFI_SUCCESS);
        CHECK_EQ(size, bits == 12 ? 1500 * 512 : sizeof(data));
        for (UINTN i = 0; i < size; i++)
            if (data[i] != pattern(i)) {
                CHECK_EQ(data[i], pattern(i));
                break;
            }
        disk_writes = 0;
        CHECK_ST(file->Delete(file), EFI_SUCCESS);
        CHECK(disk_writes <= 12);
        CHECK_EQ(memcmp(disk.data + reserved * 512, before, fat_bytes), 0);
        CHECK_EQ(memcmp(disk.data + reserved * 512 + fat_bytes, before, fat_bytes), 0);
        CHECK_ST(root->Close(root), EFI_SUCCESS);
        CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
        free(before);
        free(disk.data);
    }
}

static UINT64 free_space(EFI_FILE_PROTOCOL *root)
{
    UINT8 raw[256];
    UINTN size = sizeof(raw);
    CHECK_ST(root->GetInfo(root, (EFI_GUID *)&gFsInfoGuid, &size, raw), EFI_SUCCESS);
    return ((EFI_FILE_SYSTEM_INFO *)raw)->FreeSpace;
}

/* The FAT is scanned once, not for a size query, and the count follows changes. */
static void test_free_count(EFI_HANDLE handle)
{
    static UINT8 data[20 * 512];
    EFI_FILE_PROTOCOL *root, *file, *dir = NULL;
    UINTN size = 0;

    build_fat16();
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    root = root_volume(handle);
    disk_reads = 0;
    CHECK_ST(root->GetInfo(root, (EFI_GUID *)&gFsInfoGuid, &size, NULL), EFI_BUFFER_TOO_SMALL);
    CHECK_EQ(disk_reads, 0);
#define FREE_NOW ((FAT16_CLUSTERS - 2 - fat16_used()) * 512ULL)
    CHECK_EQ(free_space(root), FREE_NOW);
    CHECK(disk_reads > 0);
    disk_reads = 0;
    CHECK_EQ(free_space(root), FREE_NOW);
    CHECK_EQ(disk_reads, 0);

    file = open_file(root, u"file", FILE_RWC, EFI_SUCCESS);
    size = sizeof(data);
    CHECK_ST(file->Write(file, &size, data), EFI_SUCCESS);
    CHECK_EQ(free_space(root), FREE_NOW);
    CHECK_ST(resize_file(file, 700), EFI_SUCCESS);
    CHECK_EQ(free_space(root), FREE_NOW);
    CHECK_ST(resize_file(file, disk.blocks * 512), EFI_VOLUME_FULL);
    CHECK_ST(root->Open(root, &dir, (CHAR16 *)u"dir", FILE_RWC, EFI_FILE_DIRECTORY), EFI_SUCCESS);
    CHECK_EQ(free_space(root), FREE_NOW);
    CHECK_ST(dir->Delete(dir), EFI_SUCCESS);
    CHECK_ST(file->Delete(file), EFI_SUCCESS);
    CHECK_EQ(free_space(root), FREE_NOW);
    CHECK_ST(root->Close(root), EFI_SUCCESS);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
}

/* Twenty LFN slots hold 260 characters: longer than any valid name. */
static void test_overlong_name(EFI_HANDLE handle)
{
    static const UINT8 sfn[] = "LONG    TXT";
    UINT8 raw[1024], sum = 0;
    EFI_FILE_INFO *info = (EFI_FILE_INFO *)raw;
    EFI_FILE_PROTOCOL *root, *file;
    UINTN size = sizeof(raw);
    UINT8 *slot;

    build_fat16();
    slot = FAT16_ROOT;
    memset(slot, 0, 64);
    for (UINTN i = 0; i < 11; i++)
        sum = (UINT8)(((sum & 1) << 7) + (sum >> 1) + sfn[i]);
    for (UINT32 seq = 20; seq; seq--, slot += 32) {
        memset(slot, 'a', 32);
        slot[0] = (UINT8)(seq | (seq == 20 ? 0x40 : 0));
        slot[11] = 0x0F;
        slot[12] = slot[26] = slot[27] = 0;
        slot[13] = sum;
    }
    memcpy(slot, sfn, 11);
    slot[11] = 0x20;
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    root = root_volume(handle);
    CHECK_ST(root->Read(root, &size, raw), EFI_SUCCESS);
    CHECK_EQ(size, offsetof(EFI_FILE_INFO, FileName) + 9 * sizeof(CHAR16));
    CHECK(!memcmp(info->FileName, u"LONG.TXT", 9 * sizeof(CHAR16)));
    file = open_file(root, u"long.txt", EFI_FILE_MODE_READ, EFI_SUCCESS);
    CHECK_ST(file->Close(file), EFI_SUCCESS);
    CHECK_ST(root->Close(root), EFI_SUCCESS);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
}

/* ".." in the middle of a path, with a parent that is not the root. */
static void test_dotdot_path(EFI_HANDLE handle)
{
    for (UINT32 bits = 16; bits <= 32; bits += 16) {
        EFI_FILE_PROTOCOL *root, *file = NULL;

        if (bits == 16)
            build_fat16();
        else
            build_fat32();
        CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
        root = root_volume(handle);
        CHECK_ST(root->Open(root, &file, (CHAR16 *)u"a", FILE_RWC, EFI_FILE_DIRECTORY), EFI_SUCCESS);
        CHECK_ST(file->Close(file), EFI_SUCCESS);
        CHECK_ST(root->Open(root, &file, (CHAR16 *)u"a\\b", FILE_RWC, EFI_FILE_DIRECTORY), EFI_SUCCESS);
        CHECK_ST(file->Close(file), EFI_SUCCESS);
        if (bits == 32) {
            /* "a" is cluster 4, "b" is 5; the root as a parent is stored as 0. */
            CHECK(!memcmp(FAT32_CLUSTER(4) + 32, "..         ", 11));
            CHECK_EQ(rd16(FAT32_CLUSTER(4) + 32 + 26), 0);
            CHECK_EQ(rd16(FAT32_CLUSTER(5) + 32 + 26), 4);
        }
        file = open_file(root, u"a\\f.txt", FILE_RWC, EFI_SUCCESS);
        write_text(file, "nested");
        CHECK_ST(file->Close(file), EFI_SUCCESS);
        file = open_file(root, u"a\\b\\..\\f.txt", EFI_FILE_MODE_READ, EFI_SUCCESS);
        if (file) {
            read_equals(file, "nested");
            CHECK_ST(file->Close(file), EFI_SUCCESS);
        }
        file = open_file(root, u"a\\b\\..\\..\\hello.txt", EFI_FILE_MODE_READ, EFI_SUCCESS);
        if (file) {
            read_equals(file, "world");
            CHECK_ST(file->Close(file), EFI_SUCCESS);
        }
        CHECK_ST(root->Close(root), EFI_SUCCESS);
        CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
        free(disk.data);
    }
}

/* FAT32 is told apart by its layout, not by the number of clusters. */
static void test_small_fat32(EFI_HANDLE handle)
{
    static const UINT32 sectors[] = { 32 + 1200 + 60000, 32 + 1200 + 3000 };
    for (UINTN i = 0; i < ARRAY_SIZE(sectors); i++) {
        EFI_FILE_PROTOCOL *root, *file;

        build_fat32();
        wr32(disk.data + 32, sectors[i]);
        CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
        test_read(handle);
        root = root_volume(handle);
        CHECK_EQ(free_space(root), (sectors[i] - 32 - 1200 - 2) * 512ULL);
        file = open_file(root, u"new", FILE_RWC, EFI_SUCCESS);
        write_text(file, "abc");
        CHECK_ST(file->Close(file), EFI_SUCCESS);
        CHECK_EQ(rd16(disk.data + 32 * 512 + 4 * 4 + 2), 0x0FFF);
        CHECK_ST(root->Close(root), EFI_SUCCESS);
        CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
        wr16(disk.data + 17, 512);      /* a fixed root directory is not FAT32 */
        CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_NOT_FOUND);
        free(disk.data);
    }
}

/* The free count on the disk becomes "unknown" with the first FAT change. */
static void test_fsinfo(EFI_HANDLE handle)
{
    for (UINT32 valid = 0; valid < 2; valid++) {
        EFI_FILE_PROTOCOL *root, *file;
        UINT8 *info, before[512];

        build_fat32();
        wr16(disk.data + 48, 1);
        info = disk.data + 512;
        if (valid) {
            wr32(info, 0x41615252);
            wr32(info + 484, 0x61417272);
        }
        wr32(info + 488, 12345);
        wr32(info + 492, 3);
        wr32(info + 508, 0xAA550000);
        memcpy(before, info, sizeof(before));
        CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
        test_read(handle);
        CHECK(!memcmp(info, before, sizeof(before)));
        root = root_volume(handle);
        file = open_file(root, u"new", FILE_RWC, EFI_SUCCESS);
        write_text(file, "abc");
        CHECK_ST(file->Close(file), EFI_SUCCESS);
        if (valid)
            memset(before + 488, 0xFF, 4);
        CHECK(!memcmp(info, before, sizeof(before)));
        CHECK_ST(root->Close(root), EFI_SUCCESS);
        CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
        free(disk.data);
    }
}

int main(void)
{
    EFI_HANDLE handle = NULL;
    UINTN pool = 0;

    setenv("UNIT_QUIET", "1", 1);
    unit_setup_bs();
    pool = unit_pool_outstanding();
    build_fat16();
    CHECK_ST(efi_install_protocol(&handle, (EFI_GUID *)&gBlockIoGuid, 0, &block), EFI_SUCCESS);
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    test_cached_io(handle);
    test_lifecycle(handle);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
    build_fat32();
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    test_read(handle);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
    build_fat12();
    CHECK_ST(fat_sfs_install(handle, &block, &diskio), EFI_SUCCESS);
    test_read(handle);
    CHECK_ST(fat_sfs_uninstall(handle), EFI_SUCCESS);
    free(disk.data);
    test_short_fat_rejected(handle);
    test_partial_growth_rollback(handle);
    test_write_failures(handle);
    test_delete_damaged(handle);
    test_shared_handles(handle);
    test_end_marker(handle);
    test_merged_io(handle);
    test_fat_batching(handle);
    test_free_count(handle);
    test_overlong_name(handle);
    test_dotdot_path(handle);
    test_small_fat32(handle);
    test_fsinfo(handle);
    CHECK_ST(efi_uninstall_protocol(handle, (EFI_GUID *)&gBlockIoGuid, &block), EFI_SUCCESS);
    CHECK_EQ(unit_pool_outstanding(), pool);
    return unit_report();
}
