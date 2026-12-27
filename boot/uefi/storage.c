/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * storage.c - UEFI DiskIo, partition and FAT driver binding.
 *
 * USB BlockIo devices are controllers. This binding publishes DiskIo,
 * GPT/MBR partition handles and FAT SimpleFileSystem volumes, while the boot
 * services ConnectController/DisconnectController implementation drives the
 * normal UEFI lifecycle.
 */
#include "stub.h"

#define STORAGE_MAX_PARTITIONS 32
#define STORAGE_MAX_BLOCK_SIZE 4096U
#define STORAGE_MAX_GPT_ENTRY  1024U
#define DP_MEDIA_HARDDRIVE 1

typedef struct {
    EFI_DEVICE_PATH header;
    UINT32 partition_number;
    UINT64 partition_start;
    UINT64 partition_size;
    UINT8 partition_signature[16];
    UINT8 mbr_type;
    UINT8 signature_type;
} __attribute__((packed)) hard_drive_dp_t;

typedef struct storage_partition storage_partition_t;
typedef struct storage_controller storage_controller_t;

typedef struct {
    EFI_DISK_IO_PROTOCOL protocol;
    EFI_BLOCK_IO_PROTOCOL *block;
    UINT8 io_buffer[STORAGE_MAX_BLOCK_SIZE];
} storage_disk_io_t;

struct storage_partition {
    storage_partition_t *next;
    EFI_HANDLE handle;
    EFI_BLOCK_IO_PROTOCOL protocol;
    EFI_BLOCK_IO_MEDIA media;
    storage_disk_io_t disk;
    EFI_PARTITION_INFO_PROTOCOL partition;
    EFI_DEVICE_PATH *device_path;
    EFI_BLOCK_IO_PROTOCOL *parent;
    UINT64 start_lba;
};

struct storage_controller {
    storage_controller_t *next;
    EFI_HANDLE handle;
    EFI_BLOCK_IO_PROTOCOL *block;
    storage_disk_io_t *owned_disk;
    EFI_DISK_IO_PROTOCOL *disk;
    storage_partition_t *children;
    BOOLEAN mounted;
    BOOLEAN opened;
};

static EFI_DRIVER_BINDING_PROTOCOL g_storage_binding;
static EFI_HANDLE g_storage_binding_handle;
static storage_controller_t *g_storage_controllers;

static UINT32 rd32(const UINT8 *p)
{
    return (UINT32)p[0] | (UINT32)p[1] << 8 | (UINT32)p[2] << 16 | (UINT32)p[3] << 24;
}
static UINT64 rd64(const UINT8 *p) { return (UINT64)rd32(p) | (UINT64)rd32(p + 4) << 32; }

static int zero_guid(const EFI_GUID *guid)
{
    const UINT8 *p = (const UINT8 *)guid;
    for (UINTN i = 0; i < sizeof(*guid); i++)
        if (p[i])
            return 0;
    return 1;
}

static UINT64 block_bytes(EFI_BLOCK_IO_PROTOCOL *block)
{
    UINT64 blocks;
    if (!block || !block->Media || block->Media->BlockSize == 0 ||
        block->Media->LastBlock == ~0ULL)
        return 0;
    blocks = block->Media->LastBlock + 1;
    if (blocks > ~0ULL / block->Media->BlockSize)
        return 0;
    return blocks * block->Media->BlockSize;
}

static EFI_STATUS disk_io_transfer(EFI_DISK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 offset,
                                   UINTN size, void *buffer, BOOLEAN write)
{
    storage_disk_io_t *disk = (storage_disk_io_t *)This;
    EFI_BLOCK_IO_PROTOCOL *block = disk->block;
    UINT32 block_size = block && block->Media ? block->Media->BlockSize : 0;
    UINT8 *out = buffer, *scratch = disk->io_buffer;
    UINTN done = 0;

    if (!block || !block->Media || (!buffer && size))
        return EFI_INVALID_PARAMETER;
    if (!block->Media->MediaPresent)
        return EFI_NO_MEDIA;
    if (MediaId != block->Media->MediaId)
        return EFI_MEDIA_CHANGED;
    UINT64 extent = block_bytes(block);
    if (!extent || offset > extent || size > extent - offset)
        return EFI_DEVICE_ERROR;
    if (!block_size || block_size > STORAGE_MAX_BLOCK_SIZE || (block_size & (block_size - 1)))
        return EFI_DEVICE_ERROR;
    while (done < size) {
        UINT64 absolute = offset + done;
        UINT64 lba = absolute / block_size;
        UINTN inside = (UINTN)(absolute % block_size);
        UINTN take = inside ? MIN(size - done, block_size - inside)
                            : (size - done) / block_size * block_size;
        EFI_STATUS st;

        if (!take)
            take = size - done;
        if (!inside && take >= block_size) {
            st = write ? block->WriteBlocks(block, MediaId, lba, take, out + done)
                       : block->ReadBlocks(block, MediaId, lba, take, out + done);
        } else {
            st = block->ReadBlocks(block, MediaId, lba, block_size, scratch);
            if (!EFI_ERROR(st) && write) {
                memcpy(scratch + inside, out + done, take);
                st = block->WriteBlocks(block, MediaId, lba, block_size, scratch);
            } else if (!EFI_ERROR(st)) {
                memcpy(out + done, scratch + inside, take);
            }
        }
        if (EFI_ERROR(st))
            return st;
        done += take;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI disk_io_read(EFI_DISK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Offset,
                                      UINTN BufferSize, void *Buffer)
{
    return disk_io_transfer(This, MediaId, Offset, BufferSize, Buffer, FALSE);
}

static EFI_STATUS EFIAPI disk_io_write(EFI_DISK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Offset,
                                       UINTN BufferSize, void *Buffer)
{
    return disk_io_transfer(This, MediaId, Offset, BufferSize, Buffer, TRUE);
}

static EFI_STATUS partition_rw(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                               UINTN BufferSize, void *Buffer, BOOLEAN write)
{
    storage_partition_t *part = (storage_partition_t *)((UINT8 *)This -
                                                        offsetof(storage_partition_t, protocol));
    UINT64 count;

    if (!This || !This->Media || MediaId != This->Media->MediaId)
        return MediaId == (This && This->Media ? This->Media->MediaId : 0) ?
               EFI_INVALID_PARAMETER : EFI_MEDIA_CHANGED;
    if (!This->Media->MediaPresent)
        return EFI_NO_MEDIA;
    if (write && This->Media->ReadOnly)
        return EFI_WRITE_PROTECTED;
    if (!BufferSize)
        return EFI_SUCCESS;
    if (!Buffer || BufferSize % This->Media->BlockSize)
        return EFI_BAD_BUFFER_SIZE;
    count = BufferSize / This->Media->BlockSize;
    if (Lba > This->Media->LastBlock || count - 1 > This->Media->LastBlock - Lba)
        return EFI_INVALID_PARAMETER;
    return write ? part->parent->WriteBlocks(part->parent, part->parent->Media->MediaId,
                                             part->start_lba + Lba, BufferSize, Buffer)
                 : part->parent->ReadBlocks(part->parent, part->parent->Media->MediaId,
                                            part->start_lba + Lba, BufferSize, Buffer);
}

static EFI_STATUS EFIAPI partition_read(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                        UINTN BufferSize, void *Buffer)
{
    return partition_rw(This, MediaId, Lba, BufferSize, Buffer, FALSE);
}

static EFI_STATUS EFIAPI partition_write(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                         UINTN BufferSize, void *Buffer)
{
    return partition_rw(This, MediaId, Lba, BufferSize, Buffer, TRUE);
}

static EFI_STATUS EFIAPI partition_reset(EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN Extended)
{
    storage_partition_t *part = (storage_partition_t *)((UINT8 *)This -
                                                        offsetof(storage_partition_t, protocol));
    return part && part->parent ? part->parent->Reset(part->parent, Extended) : EFI_INVALID_PARAMETER;
}

static EFI_STATUS EFIAPI partition_flush(EFI_BLOCK_IO_PROTOCOL *This)
{
    storage_partition_t *part = (storage_partition_t *)((UINT8 *)This -
                                                        offsetof(storage_partition_t, protocol));
    return part && part->parent ? part->parent->FlushBlocks(part->parent) : EFI_INVALID_PARAMETER;
}

typedef struct {
    UINT64 start, count;
    UINT32 number;
    UINT8 type;
    UINT8 gpt_name[72];
    EFI_GUID type_guid, unique_guid;
    EFI_PARTITION_ENTRY_MBR mbr;
    UINT8 signature_type;
    UINT8 signature[16];
    BOOLEAN gpt;
} partition_desc_t;

static EFI_DEVICE_PATH *append_hard_drive_path(const EFI_DEVICE_PATH *parent, const partition_desc_t *part,
                                                UINT32 number)
{
    UINTN base = parent ? dp_size(parent) : 4;
    UINTN prefix = base >= 4 ? base - 4 : 0;
    UINTN size = prefix + sizeof(hard_drive_dp_t) + 4;
    UINT8 *path = bs_alloc(size);
    hard_drive_dp_t *hd;

    if (!path)
        return NULL;
    if (prefix)
        memcpy(path, parent, prefix);
    hd = (hard_drive_dp_t *)(path + prefix);
    hd->header.Type = DP_MEDIA;
    hd->header.SubType = DP_MEDIA_HARDDRIVE;
    hd->header.Length[0] = (UINT8)sizeof(*hd);
    hd->header.Length[1] = 0;
    hd->partition_number = number;
    hd->partition_start = part->start;
    hd->partition_size = part->count;
    memcpy(hd->partition_signature, part->signature, sizeof(hd->partition_signature));
    hd->mbr_type = part->type;
    hd->signature_type = part->signature_type;
    hd = (hard_drive_dp_t *)((UINT8 *)hd + sizeof(*hd));
    hd->header.Type = DP_END;
    hd->header.SubType = DP_END_ENTIRE;
    hd->header.Length[0] = 4;
    hd->header.Length[1] = 0;
    return (EFI_DEVICE_PATH *)path;
}

static int add_partition(partition_desc_t *parts, UINTN *count, const partition_desc_t *part,
                         UINT64 blocks)
{
    if (*count >= STORAGE_MAX_PARTITIONS || !part->count || part->start >= blocks ||
        part->count > blocks - part->start)
        return 0;
    for (UINTN i = 0; i < *count; i++)
        if (parts[i].start == part->start && parts[i].count == part->count)
            return 0;
    parts[(*count)++] = *part;
    return 1;
}

static EFI_STATUS read_lba(EFI_BLOCK_IO_PROTOCOL *block, UINT64 lba, void *buffer)
{
    return block->ReadBlocks(block, block->Media->MediaId, lba, block->Media->BlockSize, buffer);
}

static EFI_STATUS scan_mbr(EFI_BLOCK_IO_PROTOCOL *block, const UINT8 *sector,
                           partition_desc_t *parts, UINTN *count)
{
    UINT32 signature = rd32(sector + 440);
    UINT8 ebr[STORAGE_MAX_BLOCK_SIZE];
    UINT64 blocks = (UINT64)block->Media->LastBlock + 1;
    UINT32 logical_number = 5;

    if (sector[510] != 0x55 || sector[511] != 0xAA)
        return EFI_NOT_FOUND;
    for (UINTN i = 0; i < 4; i++) {
        const UINT8 *raw = sector + 446 + i * 16;
        partition_desc_t part;
        UINT8 type = raw[4];
        UINT64 start = rd32(raw + 8), size = rd32(raw + 12);
        if (!type || type == 0xEE || !start || !size)
            continue;
        memset(&part, 0, sizeof(part));
        part.signature_type = 1;
        memcpy(part.signature, &signature, sizeof(signature));
        if (type == 0x05 || type == 0x0F) {
            UINT64 ext_base = start, current = start;
            for (UINTN step = 0; step < STORAGE_MAX_PARTITIONS && current < blocks; step++) {
                EFI_STATUS st = read_lba(block, current, ebr);
                const UINT8 *logical, *link;
                UINT64 next;
                if (EFI_ERROR(st) || ebr[510] != 0x55 || ebr[511] != 0xAA)
                    break;
                logical = ebr + 446;
                link = ebr + 462;
                if (logical[4] && rd32(logical + 12)) {
                    memset(&part, 0, sizeof(part));
                    part.start = current + rd32(logical + 8);
                    part.count = rd32(logical + 12);
                    part.number = logical_number++;
                    part.type = logical[4];
                    part.signature_type = 1;
                    memcpy(part.signature, &signature, sizeof(signature));
                    memcpy(&part.mbr, logical, sizeof(part.mbr));
                    add_partition(parts, count, &part, blocks);
                }
                next = rd32(link + 8);
                if (!link[4] || !next || ext_base + next <= current)
                    break;
                current = ext_base + next;
            }
        } else {
            part.start = start;
            part.count = size;
            part.number = (UINT32)i + 1;
            part.type = type;
            memcpy(&part.mbr, raw, sizeof(part.mbr));
            add_partition(parts, count, &part, blocks);
        }
    }
    return *count ? EFI_SUCCESS : EFI_NOT_FOUND;
}

static EFI_STATUS scan_gpt_at(EFI_BLOCK_IO_PROTOCOL *block, UINT64 header_lba,
                              BOOLEAN backup, partition_desc_t *parts, UINTN *count)
{
    UINT8 header[4096];
    UINT8 *entry_table = NULL;
    EFI_STATUS result = EFI_NOT_FOUND;
    UINT32 header_size, entry_size, entry_count, header_crc, entries_crc;
    UINT64 table_lba, table_bytes, blocks = (UINT64)block->Media->LastBlock + 1;
    UINT64 physical_extent;

    if (blocks < 3 || EFI_ERROR(read_lba(block, header_lba, header)) ||
        memcmp(header, "EFI PART", 8))
        return EFI_NOT_FOUND;
    header_size = rd32(header + 12);
    entry_size = rd32(header + 84);
    entry_count = rd32(header + 80);
    table_lba = rd64(header + 72);
    if (header_size < 92 || header_size > block->Media->BlockSize ||
        entry_size < 128 || entry_size > STORAGE_MAX_GPT_ENTRY || !entry_count ||
        entry_count > 128 || (!backup && table_lba < 2))
        return EFI_NOT_FOUND;
    table_bytes = (UINT64)entry_count * entry_size;
    if (backup &&
        table_lba + (table_bytes + block->Media->BlockSize - 1) / block->Media->BlockSize >
                    header_lba)
        return EFI_NOT_FOUND;
    physical_extent = block_bytes(block);
    if (!physical_extent || table_lba >= blocks ||
        table_lba > ~0ULL / block->Media->BlockSize ||
        table_bytes > physical_extent - table_lba * block->Media->BlockSize)
        return EFI_NOT_FOUND;
    header_crc = rd32(header + 16);
    memset(header + 16, 0, sizeof(header_crc));
    if (crc32(header, header_size) != header_crc)
        return EFI_NOT_FOUND;
    if (EFI_ERROR(mm_alloc_pool(EfiBootServicesData, (UINTN)table_bytes, (void **)&entry_table)))
        return EFI_OUT_OF_RESOURCES;
    storage_disk_io_t disk = { .block = block };
    disk.protocol.ReadDisk = disk_io_read;
    disk.protocol.WriteDisk = disk_io_write;
    disk.protocol.Revision = EFI_DISK_IO_PROTOCOL_REVISION;
    result = disk_io_read(&disk.protocol, block->Media->MediaId,
                          table_lba * block->Media->BlockSize, (UINTN)table_bytes, entry_table);
    if (EFI_ERROR(result))
        goto out;
    entries_crc = rd32(header + 88);
    if (crc32(entry_table, (UINTN)table_bytes) != entries_crc) {
        result = EFI_NOT_FOUND;
        goto out;
    }
    for (UINT32 i = 0; i < entry_count && *count < STORAGE_MAX_PARTITIONS; i++) {
        UINT8 *entry = entry_table + (UINT64)i * entry_size;
        partition_desc_t part;
        memset(&part, 0, sizeof(part));
        memcpy(&part.type_guid, entry, sizeof(part.type_guid));
        if (zero_guid(&part.type_guid))
            continue;
        memcpy(&part.unique_guid, entry + 16, sizeof(part.unique_guid));
        part.start = rd64(entry + 32);
        part.count = rd64(entry + 40) - part.start + 1;
        if (part.start < 2 || rd64(entry + 40) < part.start ||
            part.start >= blocks || part.count > blocks - part.start)
            continue;
        part.gpt = TRUE;
        part.number = i + 1;
        part.signature_type = 2;
        memcpy(part.signature, &part.unique_guid, sizeof(part.unique_guid));
        memcpy(part.gpt_name, entry + 56, sizeof(part.gpt_name));
        add_partition(parts, count, &part, blocks);
    }
    result = *count ? EFI_SUCCESS : EFI_NOT_FOUND;
out:
    efi_free_pool(entry_table);
    return result;
}

static EFI_STATUS scan_gpt(EFI_BLOCK_IO_PROTOCOL *block, partition_desc_t *parts, UINTN *count)
{
    EFI_STATUS st = scan_gpt_at(block, 1, FALSE, parts, count);
    if (EFI_ERROR(st)) {
        *count = 0;
        st = scan_gpt_at(block, block->Media->LastBlock, TRUE, parts, count);
    }
    return st;
}

static EFI_STATUS scan_partitions(EFI_BLOCK_IO_PROTOCOL *block, partition_desc_t *parts, UINTN *count)
{
    UINT8 sector[STORAGE_MAX_BLOCK_SIZE];
    EFI_STATUS st;

    if (!block || !block->Media || !block->Media->MediaPresent ||
        block->Media->BlockSize > sizeof(sector) || !block_bytes(block))
        return EFI_INVALID_PARAMETER;
    *count = 0;
    st = read_lba(block, 0, sector);
    if (EFI_ERROR(st))
        return st;
    if (!EFI_ERROR(scan_gpt(block, parts, count)))
        return EFI_SUCCESS;
    if (!EFI_ERROR(scan_mbr(block, sector, parts, count)))
        return EFI_SUCCESS;
    *count = 0;
    return EFI_NOT_FOUND;
}

static EFI_STATUS install_partition(storage_controller_t *controller, partition_desc_t *desc)
{
    storage_partition_t *part = bs_alloc(sizeof(*part));
    EFI_DEVICE_PATH *parent_path = handle_find(controller->handle, &gDevicePathGuid);
    EFI_STATUS st;

    if (!part)
        return EFI_OUT_OF_RESOURCES;
    part->parent = controller->block;
    part->start_lba = desc->start;
    part->media.MediaId = controller->block->Media->MediaId;
    part->media.RemovableMedia = controller->block->Media->RemovableMedia;
    part->media.MediaPresent = controller->block->Media->MediaPresent;
    part->media.LogicalPartition = TRUE;
    part->media.ReadOnly = controller->block->Media->ReadOnly;
    part->media.WriteCaching = controller->block->Media->WriteCaching;
    part->media.BlockSize = controller->block->Media->BlockSize;
    part->media.IoAlign = controller->block->Media->IoAlign;
    part->media.LastBlock = desc->count - 1;
    part->protocol.Revision = EFI_BLOCK_IO_PROTOCOL_REVISION;
    part->protocol.Media = &part->media;
    part->protocol.Reset = partition_reset;
    part->protocol.ReadBlocks = partition_read;
    part->protocol.WriteBlocks = partition_write;
    part->protocol.FlushBlocks = partition_flush;
    part->disk.block = &part->protocol;
    part->disk.protocol.Revision = EFI_DISK_IO_PROTOCOL_REVISION;
    part->disk.protocol.ReadDisk = disk_io_read;
    part->disk.protocol.WriteDisk = disk_io_write;
    part->device_path = append_hard_drive_path(parent_path, desc, desc->number);
    if (!part->device_path) {
        efi_free_pool(part);
        return EFI_OUT_OF_RESOURCES;
    }
    part->partition.Revision = EFI_PARTITION_INFO_PROTOCOL_REVISION;
    part->partition.Type = desc->gpt ? EFI_PARTITION_TYPE_GPT : EFI_PARTITION_TYPE_MBR;
    if (desc->gpt) {
        static const EFI_GUID esp = { 0xc12a7328, 0xf81f, 0x11d2,
                                      { 0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b } };
        part->partition.System = guid_eq(&desc->type_guid, &esp);
        part->partition.Info.Gpt.PartitionTypeGUID = desc->type_guid;
        part->partition.Info.Gpt.UniquePartitionGUID = desc->unique_guid;
        part->partition.Info.Gpt.StartingLBA = desc->start;
        part->partition.Info.Gpt.EndingLBA = desc->start + desc->count - 1;
        memcpy(part->partition.Info.Gpt.PartitionName, desc->gpt_name, sizeof(desc->gpt_name));
    } else {
        part->partition.Info.Mbr = desc->mbr;
        part->partition.System = desc->type == 0xEF;
    }
    st = g_bs.InstallMultipleProtocolInterfaces(&part->handle,
        (EFI_GUID *)&gBlockIoGuid, &part->protocol,
        (EFI_GUID *)&gDiskIoGuid, &part->disk.protocol,
        (EFI_GUID *)&gPartitionInfoGuid, &part->partition,
        (EFI_GUID *)&gDevicePathGuid, part->device_path, NULL);
    if (EFI_ERROR(st)) {
        efi_free_pool(part->device_path);
        efi_free_pool(part);
        return st;
    }
    part->next = controller->children;
    controller->children = part;
    BOOT_INFO("storage: partition %u at LBA %lu (%lu MiB)\n", desc->number, desc->start,
              (desc->count * part->media.BlockSize) >> 20);
    return EFI_SUCCESS;
}

static storage_controller_t *controller_find(EFI_HANDLE handle)
{
    for (storage_controller_t *controller = g_storage_controllers; controller; controller = controller->next)
        if (controller->handle == handle)
            return controller;
    return NULL;
}

static EFI_STATUS EFIAPI storage_supported(EFI_DRIVER_BINDING_PROTOCOL *This,
                                            EFI_HANDLE ControllerHandle,
                                            EFI_DEVICE_PATH *RemainingDevicePath)
{
    EFI_BLOCK_IO_PROTOCOL *block = NULL;
    EFI_STATUS st;
    (void)This;
    (void)RemainingDevicePath;
    if (!handle_valid(ControllerHandle) || controller_find(ControllerHandle))
        return EFI_UNSUPPORTED;
    st = efi_handle_protocol(ControllerHandle, (EFI_GUID *)&gBlockIoGuid, (void **)&block);
    return !EFI_ERROR(st) && block && block->Media ? EFI_SUCCESS : EFI_UNSUPPORTED;
}

static EFI_STATUS EFIAPI storage_start(EFI_DRIVER_BINDING_PROTOCOL *This,
                                       EFI_HANDLE ControllerHandle,
                                       EFI_DEVICE_PATH *RemainingDevicePath)
{
    storage_controller_t *controller;
    partition_desc_t parts[STORAGE_MAX_PARTITIONS];
    UINTN count = 0;
    EFI_BLOCK_IO_PROTOCOL *block = NULL;
    EFI_STATUS st;
    (void)RemainingDevicePath;

    if (controller_find(ControllerHandle))
        return EFI_ALREADY_STARTED;
    st = g_bs.OpenProtocol(ControllerHandle, (EFI_GUID *)&gBlockIoGuid, (void **)&block,
                           This->ImageHandle, ControllerHandle,
                           EFI_OPEN_PROTOCOL_BY_DRIVER);
    if (EFI_ERROR(st))
        return st;
    controller = bs_alloc(sizeof(*controller));
    if (!controller) {
        st = EFI_OUT_OF_RESOURCES;
        goto close;
    }
    controller->handle = ControllerHandle;
    controller->block = block;
    controller->opened = TRUE;
    st = efi_handle_protocol(ControllerHandle, (EFI_GUID *)&gDiskIoGuid, (void **)&controller->disk);
    if (st == EFI_UNSUPPORTED) {
        controller->owned_disk = bs_alloc(sizeof(*controller->owned_disk));
        if (!controller->owned_disk) {
            st = EFI_OUT_OF_RESOURCES;
            goto free;
        }
        controller->owned_disk->block = block;
        controller->owned_disk->protocol.Revision = EFI_DISK_IO_PROTOCOL_REVISION;
        controller->owned_disk->protocol.ReadDisk = disk_io_read;
        controller->owned_disk->protocol.WriteDisk = disk_io_write;
        st = efi_install_protocol(&ControllerHandle, (EFI_GUID *)&gDiskIoGuid, 0,
                                  &controller->owned_disk->protocol);
        if (EFI_ERROR(st))
            goto free;
        controller->disk = &controller->owned_disk->protocol;
    } else if (EFI_ERROR(st)) {
        goto free;
    }
    if (block->Media->LogicalPartition) {
        st = fat_sfs_install(ControllerHandle, block, controller->disk);
        if (st == EFI_SUCCESS) {
            controller->mounted = TRUE;
        } else if (st == EFI_NOT_FOUND) {
            st = EFI_UNSUPPORTED;
            goto free;
        } else {
            goto free;
        }
    } else {
        st = scan_partitions(block, parts, &count);
        if (!EFI_ERROR(st) && count) {
            for (UINTN i = 0; i < count; i++) {
                st = install_partition(controller, &parts[i]);
                if (EFI_ERROR(st))
                    goto remove_children;
            }
        } else {
            st = fat_sfs_install(ControllerHandle, block, controller->disk);
            if (st == EFI_SUCCESS) {
                controller->mounted = TRUE;
            } else if (st == EFI_NOT_FOUND) {
                st = EFI_UNSUPPORTED;
                goto free;
            } else {
                goto free;
            }
        }
    }
    controller->next = g_storage_controllers;
    g_storage_controllers = controller;
    return EFI_SUCCESS;

remove_children:
    while (controller->children) {
        storage_partition_t *child = controller->children;
        controller->children = child->next;
        g_bs.UninstallMultipleProtocolInterfaces(child->handle,
            (EFI_GUID *)&gBlockIoGuid, &child->protocol,
            (EFI_GUID *)&gDiskIoGuid, &child->disk.protocol,
            (EFI_GUID *)&gPartitionInfoGuid, &child->partition,
            (EFI_GUID *)&gDevicePathGuid, child->device_path, NULL);
        efi_free_pool(child->device_path);
        efi_free_pool(child);
    }
free:
    if (controller) {
        if (controller->owned_disk) {
            efi_uninstall_protocol(ControllerHandle, (EFI_GUID *)&gDiskIoGuid,
                                   &controller->owned_disk->protocol);
            efi_free_pool(controller->owned_disk);
        }
        efi_free_pool(controller);
    }
close:
    g_bs.CloseProtocol(ControllerHandle, (EFI_GUID *)&gBlockIoGuid,
                       This->ImageHandle, ControllerHandle);
    return st;
}

static EFI_STATUS stop_controller(EFI_DRIVER_BINDING_PROTOCOL *This, storage_controller_t *controller)
{
    storage_controller_t **link = &g_storage_controllers;
    EFI_STATUS st = EFI_SUCCESS;

    if (!controller)
        return EFI_SUCCESS;
    while (controller->children) {
        storage_partition_t *child = controller->children;
        EFI_STATUS one = stop_controller(This, controller_find(child->handle));
        if (EFI_ERROR(one)) {
            st = one;
            break;
        }
        one = g_bs.UninstallMultipleProtocolInterfaces(child->handle,
            (EFI_GUID *)&gBlockIoGuid, &child->protocol,
            (EFI_GUID *)&gDiskIoGuid, &child->disk.protocol,
            (EFI_GUID *)&gPartitionInfoGuid, &child->partition,
            (EFI_GUID *)&gDevicePathGuid, child->device_path, NULL);
        if (EFI_ERROR(one)) {
            st = one;
            break;
        }
        controller->children = child->next;
        efi_free_pool(child->device_path);
        efi_free_pool(child);
    }
    if (EFI_ERROR(st))
        return st;
    if (controller->mounted) {
        st = fat_sfs_uninstall(controller->handle);
        if (EFI_ERROR(st))
            return st;
    }
    if (controller->owned_disk) {
        st = efi_uninstall_protocol(controller->handle, (EFI_GUID *)&gDiskIoGuid,
                                    &controller->owned_disk->protocol);
        if (EFI_ERROR(st))
            return st;
    }
    if (controller->opened)
        g_bs.CloseProtocol(controller->handle, (EFI_GUID *)&gBlockIoGuid,
                           This->ImageHandle, controller->handle);
    while (*link && *link != controller)
        link = &(*link)->next;
    if (*link)
        *link = controller->next;
    if (controller->owned_disk)
        efi_free_pool(controller->owned_disk);
    efi_free_pool(controller);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI storage_stop(EFI_DRIVER_BINDING_PROTOCOL *This,
                                      EFI_HANDLE ControllerHandle,
                                      UINTN NumberOfChildren, EFI_HANDLE *ChildHandleBuffer)
{
    storage_controller_t *controller = controller_find(ControllerHandle);
    if (!controller || NumberOfChildren > 1 || (NumberOfChildren && !ChildHandleBuffer))
        return EFI_NOT_STARTED;
    if (NumberOfChildren) {
        storage_partition_t **link = &controller->children;
        while (*link && (*link)->handle != ChildHandleBuffer[0])
            link = &(*link)->next;
        if (!*link)
            return EFI_NOT_FOUND;
        storage_controller_t *child_controller = controller_find((*link)->handle);
        EFI_STATUS st = child_controller ? stop_controller(This, child_controller) : EFI_SUCCESS;
        storage_partition_t *child;
        if (EFI_ERROR(st))
            return st;
        child = *link;
        st = g_bs.UninstallMultipleProtocolInterfaces(child->handle,
            (EFI_GUID *)&gBlockIoGuid, &child->protocol,
            (EFI_GUID *)&gDiskIoGuid, &child->disk.protocol,
            (EFI_GUID *)&gPartitionInfoGuid, &child->partition,
            (EFI_GUID *)&gDevicePathGuid, child->device_path, NULL);
        if (EFI_ERROR(st))
            return st;
        *link = child->next;
        efi_free_pool(child->device_path);
        efi_free_pool(child);
        return EFI_SUCCESS;
    }
    return stop_controller(This, controller);
}

EFI_STATUS storage_init(EFI_HANDLE image_handle)
{
    if (g_storage_binding_handle)
        return EFI_SUCCESS;
    if (!handle_valid(image_handle))
        return EFI_INVALID_PARAMETER;
    memset(&g_storage_binding, 0, sizeof(g_storage_binding));
    g_storage_binding.Supported = storage_supported;
    g_storage_binding.Start = storage_start;
    g_storage_binding.Stop = storage_stop;
    g_storage_binding.Version = 0x10;
    g_storage_binding.ImageHandle = image_handle;
    g_storage_binding_handle = image_handle;
    EFI_STATUS st = efi_install_protocol(&g_storage_binding_handle, (EFI_GUID *)&gDriverBindingGuid, 0,
                                         &g_storage_binding);
    if (!EFI_ERROR(st))
        g_storage_binding.DriverBindingHandle = g_storage_binding_handle;
    return st;
}

EFI_STATUS storage_connect_all(void)
{
    EFI_HANDLE *handles = NULL;
    UINTN count = 0;
    EFI_STATUS st = g_bs.LocateHandleBuffer(ByProtocol, (EFI_GUID *)&gBlockIoGuid, NULL,
                                           &count, &handles);

    if (st == EFI_NOT_FOUND)
        return EFI_SUCCESS;
    if (EFI_ERROR(st))
        return st;
    st = EFI_SUCCESS;
    for (UINTN i = 0; i < count; i++) {
        EFI_STATUS one = g_bs.ConnectController(handles[i], NULL, NULL, TRUE);
        if (EFI_ERROR(one) && !EFI_ERROR(st))
            st = one;
    }
    efi_free_pool(handles);
    return st;
}
