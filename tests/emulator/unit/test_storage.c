/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: bs.c storage.c fat_sfs.c
/*
 * MBR/GPT storage binding and recursive connection to a FAT SFS handle.
 */
#include "shim.h"

typedef struct {
    UINT8 *data;
    UINT64 blocks;
    UINT32 block_size;
    EFI_HANDLE self, raw;
} disk_t;

static disk_t disk;
static EFI_BLOCK_IO_MEDIA media;
static EFI_BLOCK_IO_MEDIA failed_media;
static UINTN raw_read_calls, largest_read;

static void wr16(UINT8 *p, UINT16 v) { p[0] = (UINT8)v; p[1] = (UINT8)(v >> 8); }
static void wr32(UINT8 *p, UINT32 v)
{
    p[0] = (UINT8)v;
    p[1] = (UINT8)(v >> 8);
    p[2] = (UINT8)(v >> 16);
    p[3] = (UINT8)(v >> 24);
}
static UINT32 rd32(const UINT8 *p)
{
    return (UINT32)p[0] | (UINT32)p[1] << 8 | (UINT32)p[2] << 16 | (UINT32)p[3] << 24;
}

static EFI_STATUS EFIAPI raw_reset(EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN Extended)
{
    (void)This;
    (void)Extended;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI raw_rw(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                UINTN BufferSize, void *Buffer, BOOLEAN write)
{
    UINT32 block_size = disk.block_size;
    if (!This || MediaId != This->Media->MediaId || BufferSize % block_size ||
        Lba > disk.blocks || BufferSize / block_size > disk.blocks - Lba)
        return EFI_INVALID_PARAMETER;
    if (!Buffer)
        return EFI_INVALID_PARAMETER;
    if (!write) {
        raw_read_calls++;
        largest_read = MAX(largest_read, BufferSize);
    }
    if (write)
        memcpy(disk.data + Lba * block_size, Buffer, BufferSize);
    else
        memcpy(Buffer, disk.data + Lba * block_size, BufferSize);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI raw_read(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                  UINTN BufferSize, void *Buffer)
{
    return raw_rw(This, MediaId, Lba, BufferSize, Buffer, FALSE);
}

static EFI_STATUS EFIAPI raw_write(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                   UINTN BufferSize, void *Buffer)
{
    if (This->Media->ReadOnly)
        return EFI_WRITE_PROTECTED;
    return raw_rw(This, MediaId, Lba, BufferSize, Buffer, TRUE);
}

static EFI_STATUS EFIAPI raw_flush(EFI_BLOCK_IO_PROTOCOL *This)
{
    (void)This;
    return EFI_SUCCESS;
}

static EFI_BLOCK_IO_PROTOCOL raw_block = {
    EFI_BLOCK_IO_PROTOCOL_REVISION, &media, raw_reset, raw_read, raw_write, raw_flush
};
static EFI_STATUS EFIAPI failed_read(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                     UINTN BufferSize, void *Buffer)
{
    (void)This;
    (void)MediaId;
    (void)Lba;
    (void)BufferSize;
    (void)Buffer;
    return EFI_DEVICE_ERROR;
}
static EFI_BLOCK_IO_PROTOCOL failed_block = {
    EFI_BLOCK_IO_PROTOCOL_REVISION, &failed_media, raw_reset, failed_read, failed_read, raw_flush
};

static UINT8 raw_path[] = {
    DP_HARDWARE, DP_HW_VENDOR, 20, 0,
    0xAA, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    DP_END, DP_END_ENTIRE, 4, 0
};
static UINT8 failed_path[] = {
    DP_HARDWARE, DP_HW_VENDOR, 20, 0,
    0xBB, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    DP_END, DP_END_ENTIRE, 4, 0
};

static void build_disk(void)
{
    const UINT32 sectors = 12000, bps = 512, part_lba = 64;
    const UINT32 reserved = 1, fats = 2, fat_sectors = 48, root_entries = 512;
    const UINT32 root_sectors = root_entries * 32 / bps;
    const UINT32 data_sector = reserved + fats * fat_sectors + root_sectors;
    UINT8 *mbr, *vbr, *fat, *root;

    disk.blocks = sectors;
    disk.block_size = bps;
    disk.data = calloc(sectors, bps);
    CHECK(disk.data != NULL);
    mbr = disk.data;
    mbr[510] = 0x55;
    mbr[511] = 0xAA;
    wr32(mbr + 440, 0x12345678);
    mbr[446 + 4] = 0x06;
    wr32(mbr + 446 + 8, part_lba);
    wr32(mbr + 446 + 12, sectors - part_lba);

    vbr = disk.data + (UINT64)part_lba * bps;
    vbr[0] = 0xEB;
    vbr[1] = 0x58;
    vbr[2] = 0x90;
    memcpy(vbr + 3, "PS4FAT16", 8);
    wr16(vbr + 11, bps);
    vbr[13] = 1;
    wr16(vbr + 14, reserved);
    vbr[16] = fats;
    wr16(vbr + 17, root_entries);
    wr16(vbr + 19, sectors - part_lba);
    vbr[21] = 0xF8;
    wr16(vbr + 22, fat_sectors);
    vbr[38] = 0x29;
    memcpy(vbr + 43, "EFI DISK   ", 11);
    memcpy(vbr + 54, "FAT16   ", 8);
    vbr[510] = vbr[511] = 0;
    vbr[510] = 0x55;
    vbr[511] = 0xAA;
    for (UINT32 i = 0; i < fats; i++) {
        fat = vbr + (reserved + i * fat_sectors) * bps;
        wr16(fat, 0xFFF8);
        wr16(fat + 2, 0xFFFF);
        wr16(fat + 4, 0xFFFF);
    }
    root = vbr + (reserved + fats * fat_sectors) * bps;
    memcpy(root, "BOOTX64 EFI", 11);
    root[11] = 0x20;
    wr16(root + 26, 2);
    wr32(root + 28, 4);
    memcpy(vbr + data_sector * bps, "TEST", 4);

    media = (EFI_BLOCK_IO_MEDIA){
        .MediaId = 3, .RemovableMedia = TRUE, .MediaPresent = TRUE,
        .BlockSize = bps, .IoAlign = 1, .LastBlock = sectors - 1
    };
}

static UINT32 hard_drive_number(EFI_DEVICE_PATH *path)
{
    while (!dp_is_end(path)) {
        if (path->Type == DP_MEDIA && path->SubType == 1)
            return rd32((const UINT8 *)path + 4);
        path = dp_next(path);
    }
    return 0;
}

static void test_bind_and_stop(UINT32 partition_type, UINT32 partition_number,
                               EFI_STATUS connect_status)
{
    EFI_HANDLE *handles = NULL;
    EFI_BLOCK_IO_PROTOCOL *part = NULL;
    EFI_DISK_IO_PROTOCOL *diskio = NULL;
    EFI_PARTITION_INFO_PROTOCOL *info = NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *sfs = NULL;
    EFI_DEVICE_PATH *path = NULL;
    EFI_FILE_PROTOCOL *root = NULL, *file = NULL;
    UINTN count = 0, size;
    EFI_OPEN_PROTOCOL_INFORMATION_ENTRY *open_info = NULL;
    UINT8 bytes[4] = { 0 };
    UINT8 sector_run[2048];
    UINTN calls;

    CHECK_ST(storage_init(disk.self), EFI_SUCCESS);
    CHECK_ST(storage_connect_all(), connect_status);
    CHECK_ST(g_bs.LocateHandleBuffer(ByProtocol, (EFI_GUID *)&gSfsGuid, NULL, &count, &handles),
             EFI_SUCCESS);
    CHECK_EQ(count, 1);
    CHECK(handles != NULL);
    if (!handles)
        return;
    CHECK_ST(g_bs.HandleProtocol(handles[0], (EFI_GUID *)&gBlockIoGuid, (void **)&part), EFI_SUCCESS);
    CHECK(part && part->Media->LogicalPartition);
    CHECK_ST(g_bs.HandleProtocol(handles[0], (EFI_GUID *)&gDiskIoGuid, (void **)&diskio), EFI_SUCCESS);
    CHECK_ST(g_bs.HandleProtocol(handles[0], (EFI_GUID *)&gPartitionInfoGuid, (void **)&info), EFI_SUCCESS);
    CHECK(info && info->Type == partition_type);
    CHECK_ST(g_bs.HandleProtocol(handles[0], (EFI_GUID *)&gDevicePathGuid, (void **)&path), EFI_SUCCESS);
    CHECK(path && dp_size(path) > dp_size((EFI_DEVICE_PATH *)raw_path));
    CHECK_EQ(hard_drive_number(path), partition_number);

    size = sizeof(bytes);
    CHECK_ST(diskio->ReadDisk(diskio, part->Media->MediaId, 0, size, bytes), EFI_SUCCESS);
    CHECK(bytes[0] == 0xEB);
    calls = raw_read_calls;
    CHECK_ST(diskio->ReadDisk(diskio, part->Media->MediaId, 0, sizeof(sector_run), sector_run),
             EFI_SUCCESS);
    CHECK_EQ(raw_read_calls, calls + 1);
    CHECK(largest_read >= sizeof(sector_run));
    CHECK_ST(g_bs.HandleProtocol(handles[0], (EFI_GUID *)&gSfsGuid, (void **)&sfs), EFI_SUCCESS);
    CHECK_ST(sfs->OpenVolume(sfs, &root), EFI_SUCCESS);
    CHECK_ST(root->Open(root, &file, (CHAR16 *)u"\\BOOTX64.EFI", EFI_FILE_MODE_READ, 0), EFI_SUCCESS);
    size = sizeof(bytes);
    CHECK_ST(file->Read(file, &size, bytes), EFI_SUCCESS);
    CHECK(size == 4 && !memcmp(bytes, "TEST", 4));
    CHECK_ST(file->Close(file), EFI_SUCCESS);
    CHECK_ST(root->Close(root), EFI_SUCCESS);

    CHECK_ST(g_bs.OpenProtocolInformation(disk.raw, (EFI_GUID *)&gBlockIoGuid,
                                          (void **)&open_info, &count), EFI_SUCCESS);
    CHECK(count == 1 && open_info->Attributes == EFI_OPEN_PROTOCOL_BY_DRIVER);
    g_bs.FreePool(open_info);
    CHECK_ST(g_bs.DisconnectController(disk.raw, NULL, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.OpenProtocolInformation(disk.raw, (EFI_GUID *)&gBlockIoGuid,
                                          (void **)&open_info, &count), EFI_SUCCESS);
    CHECK_EQ(count, 0);
    g_bs.FreePool(open_info);
    CHECK_ST(g_bs.HandleProtocol(handles[0], (EFI_GUID *)&gSfsGuid, (void **)&sfs),
             EFI_INVALID_PARAMETER);
    g_bs.FreePool(handles);
}

static void build_gpt(void)
{
    const UINT64 part_lba = 64, last_lba = disk.blocks - 1;
    UINT8 *mbr, *header, *entry;
    build_disk();
    mbr = disk.data;
    memset(mbr + 446, 0, 64);
    mbr[446 + 4] = 0xEE;
    wr32(mbr + 446 + 8, 1);
    wr32(mbr + 446 + 12, (UINT32)last_lba);
    header = disk.data + disk.block_size;
    memcpy(header, "EFI PART", 8);
    wr32(header + 12, 92);
    *(UINT64 *)(header + 24) = 1;
    *(UINT64 *)(header + 32) = last_lba;
    *(UINT64 *)(header + 40) = part_lba;
    *(UINT64 *)(header + 48) = last_lba;
    *(UINT64 *)(header + 72) = 2;
    wr32(header + 80, 4);
    wr32(header + 84, 128);
    entry = disk.data + 2 * disk.block_size + 2 * 128;
    entry[0] = 1;
    entry[16] = 2;
    *(UINT64 *)(entry + 32) = part_lba;
    *(UINT64 *)(entry + 40) = last_lba;
    wr32(header + 88, crc32(disk.data + 2 * disk.block_size, 4 * 128));
    wr32(header + 16, 0);
    wr32(header + 16, crc32(header, 92));
}

static void install_backup_gpt(void)
{
    UINT8 *primary = disk.data + disk.block_size;
    UINT8 *backup = disk.data + (disk.blocks - 1) * disk.block_size;
    UINT8 *entries = disk.data + (disk.blocks - 2) * disk.block_size;
    UINT8 valid_entry[128];
    UINT32 crc;
    memcpy(valid_entry, disk.data + 2 * disk.block_size + 2 * 128, sizeof(valid_entry));
    memset(entries, 0, disk.block_size);
    memset(entries + 0, 0, 128);
    memset(entries + 128, 0, 128);
    memcpy(entries + 2 * 128, valid_entry, sizeof(valid_entry));
    memset(entries + 3 * 128, 0, 128);
    memcpy(backup, primary, disk.block_size);
    *(UINT64 *)(backup + 24) = disk.blocks - 1;
    *(UINT64 *)(backup + 72) = disk.blocks - 2;
    crc = crc32(entries, 4 * 128);
    wr32(backup + 88, crc);
    wr32(backup + 16, 0);
    wr32(backup + 16, crc32(backup, 92));
    disk.data[disk.block_size] ^= 0x80;
}

static void test_wrapped_gpt(EFI_HANDLE self)
{
    UINT8 *header;
    UINTN count = 0;
    EFI_HANDLE *handles = NULL;
    build_gpt();
    header = disk.data + disk.block_size;
    *(UINT64 *)(header + 72) = ~0ULL;
    wr32(header + 16, 0);
    wr32(header + 16, crc32(header, 92));
    CHECK_ST(storage_init(self), EFI_SUCCESS);
    CHECK_ST(storage_connect_all(), EFI_SUCCESS);
    CHECK_ST(g_bs.LocateHandleBuffer(ByProtocol, (EFI_GUID *)&gSfsGuid, NULL, &count, &handles),
             EFI_NOT_FOUND);
}

int main(void)
{
    static const EFI_GUID marker = { 0x12345678, 0, 0, { 0 } };
    EFI_HANDLE failed = NULL;
    setenv("UNIT_QUIET", "1", 1);
    bs_init();
    build_disk();
    CHECK_ST(g_bs.InstallProtocolInterface(&disk.self, (EFI_GUID *)&marker, 0, &disk), EFI_SUCCESS);
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&disk.raw,
        (EFI_GUID *)&gBlockIoGuid, &raw_block,
        (EFI_GUID *)&gDevicePathGuid, raw_path, NULL), EFI_SUCCESS);
    failed_media = media;
    CHECK_ST(g_bs.InstallMultipleProtocolInterfaces(&failed,
        (EFI_GUID *)&gBlockIoGuid, &failed_block,
        (EFI_GUID *)&gDevicePathGuid, failed_path, NULL), EFI_SUCCESS);
    test_bind_and_stop(EFI_PARTITION_TYPE_MBR, 1, EFI_DEVICE_ERROR);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(failed,
        (EFI_GUID *)&gBlockIoGuid, &failed_block,
        (EFI_GUID *)&gDevicePathGuid, failed_path, NULL), EFI_SUCCESS);
    failed = NULL;
    free(disk.data);
    build_gpt();
    test_bind_and_stop(EFI_PARTITION_TYPE_GPT, 3, EFI_SUCCESS);
    free(disk.data);
    build_gpt();
    install_backup_gpt();
    test_bind_and_stop(EFI_PARTITION_TYPE_GPT, 3, EFI_SUCCESS);
    free(disk.data);
    test_wrapped_gpt(disk.self);
    free(disk.data);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(disk.raw,
        (EFI_GUID *)&gBlockIoGuid, &raw_block,
        (EFI_GUID *)&gDevicePathGuid, raw_path, NULL), EFI_SUCCESS);
    CHECK_ST(g_bs.UninstallProtocolInterface(disk.self, (EFI_GUID *)&marker, &disk), EFI_SUCCESS);
    CHECK_EQ(unit_pool_outstanding(), 0);
    return unit_report();
}
