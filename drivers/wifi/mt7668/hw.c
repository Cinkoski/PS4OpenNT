/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Chip bring-up: ownership, ROM patch, N9/CR4 RAM code, NIC capability
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 * NOTES:       Milestones logged as M2 (chip id), M3 (ROM patch),
 *              M4 (RAM code, WLAN ready) and M5 (MAC address).
 *              Every wait is bounded; on failure the adapter fails to start.
 */

#include "mt7668.h"
#include <ps4/ps4fw_path.h>

#define MT_TX_INIT_CREDITS          8
#define MT_EVENT_TIMEOUT_MS         3000
#define MT_START_TIMEOUT_MS         5000
#define MT_OWN_TIMEOUT_MS           2000
#define MT_READY_TIMEOUT_MS         3000
#define MT_RUNTIME_CREDIT_WAIT_MS   500

static
VOID
MtPut16(PUCHAR Buffer, ULONG Offset, USHORT Value)
{
    Buffer[Offset] = (UCHAR)Value;
    Buffer[Offset + 1] = (UCHAR)(Value >> 8);
}

static
VOID
MtPut32(PUCHAR Buffer, ULONG Offset, ULONG Value)
{
    MtPut16(Buffer, Offset, (USHORT)Value);
    MtPut16(Buffer, Offset + 2, (USHORT)(Value >> 16));
}

static
USHORT
MtGet16(const UCHAR *Buffer, ULONG Offset)
{
    return (USHORT)(Buffer[Offset] | (Buffer[Offset + 1] << 8));
}

static
ULONG
MtGet32(const UCHAR *Buffer, ULONG Offset)
{
    return MtGet16(Buffer, Offset) | ((ULONG)MtGet16(Buffer, Offset + 2) << 16);
}

static
VOID
MtDumpState(
    _In_ PMT_ADAPTER Adapter,
    _In_z_ PCSTR Where)
{
    ULONG Wcir, Whlpcr, Wrplr, Wasr, Swpcdbgr, D2h;

    MtReadMcr(Adapter, MCR_WCIR, &Wcir);
    MtReadMcr(Adapter, MCR_WHLPCR, &Whlpcr);
    MtReadMcr(Adapter, MCR_WRPLR, &Wrplr);
    MtReadMcr(Adapter, MCR_WASR, &Wasr);
    MtReadMcr(Adapter, MCR_SWPCDBGR, &Swpcdbgr);
    MtReadMcr(Adapter, MCR_D2HRM0R, &D2h);
    MtLog("%s: WCIR=%08lx WHLPCR=%08lx WRPLR=%08lx WASR=%08lx SWPCDBGR=%08lx D2HRM0R=%08lx",
          Where, Wcir, Whlpcr, Wrplr, Wasr, Swpcdbgr, D2h);
}

static
NTSTATUS
MtLoadFile(
    _In_z_ PCWSTR FileName,
    _Out_ PUCHAR *Data,
    _Out_ PULONG Length)
{
    FILE_STANDARD_INFORMATION FileInfo;
    IO_STATUS_BLOCK IoStatus;
    HANDLE Handle;
    NTSTATUS Status;
    PUCHAR Buffer;
    ULONG Size;

    *Data = NULL;
    *Length = 0;

    Status = Ps4FwOpenFile(FileName, &Handle);
    if (!NT_SUCCESS(Status))
    {
        MtLog("%ws is missing from C:\\FW: 0x%08lx", Ps4FwFileName(FileName), Status);
        return Status;
    }

    Status = ZwQueryInformationFile(Handle, &IoStatus, &FileInfo, sizeof(FileInfo), FileStandardInformation);
    if (!NT_SUCCESS(Status) ||
        FileInfo.EndOfFile.QuadPart < 2 * MT_FW_TAILER_LENGTH ||
        FileInfo.EndOfFile.QuadPart > MT_FIRMWARE_MAX_SIZE)
    {
        ZwClose(Handle);
        MtLog("bad firmware file %ws: 0x%08lx", FileName, Status);
        return NT_SUCCESS(Status) ? STATUS_INVALID_IMAGE_FORMAT : Status;
    }

    Size = (ULONG)FileInfo.EndOfFile.QuadPart;
    Buffer = ExAllocatePoolWithTag(PagedPool, Size, MT_TAG);
    if (!Buffer)
    {
        ZwClose(Handle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = ZwReadFile(Handle, NULL, NULL, NULL, &IoStatus, Buffer, Size, NULL, NULL);
    ZwClose(Handle);
    if (!NT_SUCCESS(Status) || IoStatus.Information != Size)
    {
        ExFreePoolWithTag(Buffer, MT_TAG);
        MtLog("reading %ws failed: 0x%08lx", FileName, Status);
        return NT_SUCCESS(Status) ? STATUS_END_OF_FILE : Status;
    }

    *Data = Buffer;
    *Length = Size;
    return STATUS_SUCCESS;
}

/* Report every missing RAM image before the chip is touched, so that a partial
 * firmware set never leaves one of its two processors running alone. */
static
NTSTATUS
MtCheckRamFiles(VOID)
{
    PCWSTR Files[] = { MT_N9_FILE, MT_CR4_FILE };
    NTSTATUS Status, Result = STATUS_SUCCESS;
    HANDLE Handle;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Files); i++)
    {
        Status = Ps4FwOpenFile(Files[i], &Handle);
        if (NT_SUCCESS(Status))
        {
            ZwClose(Handle);
            continue;
        }
        MtLog("%ws is missing from C:\\FW: 0x%08lx", Ps4FwFileName(Files[i]), Status);
        Result = Status;
    }
    return Result;
}

static
UCHAR
MtNextSeq(
    _In_ PMT_ADAPTER Adapter)
{
    if (++Adapter->CmdSeq == 0)
        Adapter->CmdSeq = 1;
    return Adapter->CmdSeq;
}

/* TC0 carries the CPU queue count on SDIO; init commands use it exclusively */
static
NTSTATUS
MtAcquireTxCredit(
    _In_ PMT_ADAPTER Adapter)
{
    USHORT Counts[16];
    ULONG Index, Freed;
    ULONG Whisr;
    ULONGLONG Deadline = KeQueryInterruptTime() + 1000 * 10000ULL;

    while (Adapter->TxCredits == 0)
    {
        if (KeQueryInterruptTime() > Deadline)
        {
            MtReadMcrBlock(Adapter, MCR_WTQCR0, Counts, sizeof(Counts));
            MtReadMcr(Adapter, MCR_WHISR, &Whisr);
            MtLog("no TX credit after 1 s: WTQCR0=%04x/%04x WHISR=%08lx",
                  Counts[0], Counts[1], Whisr);
            return STATUS_IO_TIMEOUT;
        }

        if (!NT_SUCCESS(MtReadMcrBlock(Adapter, MCR_WTQCR0, Counts, sizeof(Counts))))
            return STATUS_DEVICE_DATA_ERROR;

        for (Index = 0, Freed = 0; Index < RTL_NUMBER_OF(Counts); Index++)
            Freed += Counts[Index];
        Adapter->TxCredits = min(Adapter->TxCredits + Freed, (ULONG)MT_TX_INIT_CREDITS);
        if (Adapter->TxCredits == 0)
            MtSleep(1);
    }

    Adapter->TxCredits--;
    return STATUS_SUCCESS;
}

static
NTSTATUS
MtSendPacket(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(Length) const UCHAR *Packet,
    _In_ ULONG Length)
{
    NTSTATUS Status;

    Status = MtAcquireTxCredit(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = MtPortWrite(Adapter, Packet, Length);
    if (!NT_SUCCESS(Status) && Adapter->TxCredits < MT_TX_INIT_CREDITS)
        Adapter->TxCredits++;
    return Status;
}

static
NTSTATUS
MtSendInitCommand(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR Cid,
    _In_ UCHAR HeaderFormat,
    _In_reads_bytes_opt_(PayloadLength) const VOID *Payload,
    _In_ ULONG PayloadLength,
    _Out_ PUCHAR Seq)
{
    UCHAR Packet[MT_CMD_HEADER_LENGTH + 16];
    ULONG Length = MT_CMD_HEADER_LENGTH + PayloadLength;

    if (PayloadLength > 16)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Packet, sizeof(Packet));
    *Seq = MtNextSeq(Adapter);
    MtPut16(Packet, 0, (USHORT)Length);
    MtPut16(Packet, 2, MT_CMD_PQ_ID);
    Packet[5] = HeaderFormat;
    Packet[7] = MT_PKT_FT_CMD;
    Packet[36] = Cid;
    Packet[37] = MT_CMD_PACKET_TYPE_ID;
    Packet[39] = *Seq;
    if (PayloadLength)
        RtlCopyMemory(Packet + MT_CMD_HEADER_LENGTH, Payload, PayloadLength);

    return MtSendPacket(Adapter, Packet, Length);
}

static
NTSTATUS
MtSendCommand(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR Cid,
    _In_ BOOLEAN Set,
    _In_reads_bytes_opt_(PayloadLength) const VOID *Payload,
    _In_ ULONG PayloadLength,
    _Out_ PUCHAR Seq)
{
    UCHAR Packet[MT_CMD_HEADER_LENGTH + 0x100];
    ULONG Length = MT_CMD_HEADER_LENGTH + PayloadLength;

    if (PayloadLength > 0x100)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Packet, sizeof(Packet));
    *Seq = MtNextSeq(Adapter);
    MtPut16(Packet, 0, (USHORT)Length);
    MtPut16(Packet, 2, MT_CMD_PQ_ID);
    Packet[5] = MT_CMD_PACKET_TYPE_ID;
    Packet[7] = MT_PKT_FT_CMD;
    MtPut16(Packet, 32, (USHORT)(Length - 32));
    MtPut16(Packet, 34, MT_CMD_PQ_ID);
    Packet[36] = Cid;
    Packet[37] = MT_CMD_PACKET_TYPE_ID;
    Packet[38] = Set ? 1 : 0;
    Packet[39] = *Seq;
    Packet[42] = MT_S2D_INDEX_CMD_H2N_H2C;
    if (PayloadLength)
        RtlCopyMemory(Packet + MT_CMD_HEADER_LENGTH, Payload, PayloadLength);

    return MtSendPacket(Adapter, Packet, Length);
}

static
NTSTATUS
MtSendExtCommand(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR ExtenCid,
    _In_ BOOLEAN Set,
    _In_reads_bytes_opt_(PayloadLength) const VOID *Payload,
    _In_ ULONG PayloadLength,
    _Out_ PUCHAR Seq)
{
    PUCHAR Packet = Adapter->TxBuffer;
    ULONG Length = MT_CMD_HEADER_LENGTH + PayloadLength;

    if (PayloadLength > MT_CMD_MAX_PAYLOAD || Length > MT_TX_BUFFER_SIZE)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Packet, MT_CMD_HEADER_LENGTH);
    *Seq = MtNextSeq(Adapter);
    MtPut16(Packet, 0, (USHORT)Length);
    MtPut16(Packet, 2, MT_CMD_PQ_ID);
    Packet[5] = MT_CMD_PACKET_TYPE_ID;
    Packet[7] = MT_PKT_FT_CMD;
    MtPut16(Packet, 32, (USHORT)(Length - 32));
    MtPut16(Packet, 34, MT_CMD_PQ_ID);
    Packet[36] = CMD_ID_LAYER_0_EXT_MAGIC_NUM;
    Packet[37] = MT_CMD_PACKET_TYPE_ID;
    Packet[38] = Set ? 1 : 0;
    Packet[39] = *Seq;
    Packet[41] = ExtenCid;
    Packet[42] = MT_S2D_INDEX_CMD_H2N_H2C;
    if (PayloadLength && Payload)
        RtlCopyMemory(Packet + MT_CMD_HEADER_LENGTH, Payload, PayloadLength);

    return MtSendPacket(Adapter, Packet, Length);
}

/* Polls WRPLR for one RX packet and reads it into RxBuffer */
static
NTSTATUS
MtReceivePacket(
    _In_ PMT_ADAPTER Adapter,
    _In_ ULONG TimeoutMs)
{
    ULONG Wrplr = 0, Length = 0, Port = 0, Polls, Whisr;
    ULONGLONG Deadline = KeQueryInterruptTime() + TimeoutMs * 10000ULL;
    NTSTATUS Status;

    for (Polls = 0; ; Polls++)
    {
        if (KeQueryInterruptTime() > Deadline)
        {
            MtReadMcr(Adapter, MCR_WHISR, &Whisr);
            MtLog("no event after %lu ms (WHISR=%08lx)", TimeoutMs, Whisr);
            MtDumpState(Adapter, "event timeout");
            return STATUS_IO_TIMEOUT;
        }
        Status = MtReadMcr(Adapter, MCR_WRPLR, &Wrplr);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Wrplr & 0xFFFF)
        {
            Length = Wrplr & 0xFFFF;
            Port = MCR_WRDR0;
            break;
        }
        if (Wrplr >> 16)
        {
            Length = Wrplr >> 16;
            Port = MCR_WRDR1;
            break;
        }
        if (Polls < 40)
            KeStallExecutionProcessor(50);
        else
            MtSleep(1);
    }

    if (Length == 0xFFFF || Length < MT_EVT_BUFFER || Length + 8 > MT_RX_BUFFER_SIZE)
    {
        MtLog("bad RX length 0x%lx (WRPLR=%08lx)", Length, Wrplr);
        return STATUS_DEVICE_DATA_ERROR;
    }

    return MtPortRead(Adapter, Port, Length);
}

static
NTSTATUS
MtWaitEvent(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR Eid,
    _In_ UCHAR Seq,
    _In_ ULONG TimeoutMs)
{
    NTSTATUS Status;
    ULONG Tries;

    for (Tries = 0; Tries < 24; Tries++)
    {
        Status = MtReceivePacket(Adapter, TimeoutMs);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Adapter->RxBuffer[MT_EVT_EID] == Eid && Adapter->RxBuffer[MT_EVT_SEQ] == Seq)
            return STATUS_SUCCESS;

        MtLog("skipping event eid 0x%02x seq %u len %u (want eid 0x%02x seq %u)",
              Adapter->RxBuffer[MT_EVT_EID], Adapter->RxBuffer[MT_EVT_SEQ],
              MtGet16(Adapter->RxBuffer, MT_EVT_LENGTH), Eid, Seq);
    }
    return STATUS_DEVICE_PROTOCOL_ERROR;
}

static
NTSTATUS
MtInitCommandResult(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR Cid,
    _In_ UCHAR HeaderFormat,
    _In_reads_bytes_opt_(PayloadLength) const VOID *Payload,
    _In_ ULONG PayloadLength,
    _In_ ULONG TimeoutMs,
    _In_z_ PCSTR Name)
{
    NTSTATUS Status;
    UCHAR Seq;
    UCHAR Result;

    Status = MtSendInitCommand(Adapter, Cid, HeaderFormat, Payload, PayloadLength, &Seq);
    if (!NT_SUCCESS(Status))
    {
        MtLog("%s: send failed 0x%08lx", Name, Status);
        return Status;
    }

    Status = MtWaitEvent(Adapter, INIT_EVENT_CMD_RESULT, Seq, TimeoutMs);
    if (!NT_SUCCESS(Status))
    {
        MtLog("%s: no result 0x%08lx", Name, Status);
        return Status;
    }

    Result = Adapter->RxBuffer[MT_INIT_EVT_BUFFER];
    if (Result != 0)
    {
        MtLog("%s: rejected, status %u", Name, Result);
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
MtReadChipReg(
    _In_ PMT_ADAPTER Adapter,
    _In_ ULONG Addr,
    _Out_ PULONG Value)
{
    UCHAR Payload[12];
    UCHAR Seq = 0;
    ULONG EvtAddr, EvtVal;
    NTSTATUS Status;

    *Value = 0;

    RtlZeroMemory(Payload, sizeof(Payload));
    MtPut32(Payload, 4, Addr);

    Status = MtSendInitCommand(Adapter, INIT_CMD_ACCESS_REG, MT_CMD_PACKET_TYPE_ID,
                               Payload, sizeof(Payload), &Seq);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = MtWaitEvent(Adapter, INIT_EVENT_ACCESS_REG, Seq, MT_EVENT_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Adapter->RxLength < MT_INIT_EVT_BUFFER + 8)
        return STATUS_DEVICE_DATA_ERROR;

    EvtAddr = MtGet32(Adapter->RxBuffer, MT_INIT_EVT_BUFFER);
    EvtVal = MtGet32(Adapter->RxBuffer, MT_INIT_EVT_BUFFER + 4);
    if (EvtAddr != Addr)
        return STATUS_DEVICE_PROTOCOL_ERROR;

    *Value = EvtVal;
    return STATUS_SUCCESS;
}

/* Sends Length bytes as PDA download packets, 1408 bytes at a time */
static
NTSTATUS
MtSendFirmwareData(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PUCHAR Packet;
    ULONG Offset, Chunk, Count = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    Packet = MtAllocate(MT_CMD_HEADER_LENGTH + MT_FW_CHUNK_SIZE);
    if (!Packet)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (Offset = 0; Offset < Length; Offset += Chunk, Count++)
    {
        Chunk = min(Length - Offset, (ULONG)MT_FW_CHUNK_SIZE);

        RtlZeroMemory(Packet, MT_CMD_HEADER_LENGTH);
        MtPut16(Packet, 0, (USHORT)(MT_CMD_HEADER_LENGTH + Chunk));
        MtPut16(Packet, 2, MT_CMD_PDA_PQ_ID);
        Packet[5] = MT_CMD_PACKET_TYPE_ID;
        Packet[7] = MT_PKT_FT_PDA_FWDL;
        Packet[37] = MT_CMD_PACKET_TYPE_ID;
        RtlCopyMemory(Packet + MT_CMD_HEADER_LENGTH, Data + Offset, Chunk);

        /* PDA (0xF800) scatter writes go directly to WTDR1 and are not accounted in WTQCR0.
         * Synchronous SDIO CMD53 completion already paces the hardware write. */
        Status = MtPortWrite(Adapter, Packet, MT_CMD_HEADER_LENGTH + Chunk);
        if (!NT_SUCCESS(Status))
        {
            MtLog("firmware chunk %lu at offset 0x%lx failed 0x%08lx", Count, Offset, Status);
            break;
        }
        if ((Count & 63) == 63)
            MtLog("  ... %lu/%lu bytes", Offset + Chunk, Length);
    }

    MtFree(Packet);
    return Status;
}

static
NTSTATUS
MtAcquireDriverOwn(
    _In_ PMT_ADAPTER Adapter)
{
    ULONG Value = 0, Waited;
    NTSTATUS Status;

    Status = MtReadMcr(Adapter, MCR_WHLPCR, &Value);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Value & WHLPCR_IS_DRIVER_OWN)
    {
        Adapter->DriverOwn = TRUE;
        return STATUS_SUCCESS;
    }

    MtWriteMcr(Adapter, MCR_WHLPCR, WHLPCR_FW_OWN_REQ_CLR);
    for (Waited = 0; Waited < MT_OWN_TIMEOUT_MS; Waited += 5)
    {
        MtSleep(5);
        if (NT_SUCCESS(MtReadMcr(Adapter, MCR_WHLPCR, &Value)) && (Value & WHLPCR_IS_DRIVER_OWN))
        {
            Adapter->DriverOwn = TRUE;
            MtLog("driver own after %lu ms", Waited + 5);
            return STATUS_SUCCESS;
        }
    }

    MtLog("driver own timeout (WHLPCR=%08lx)", Value);
    return STATUS_IO_TIMEOUT;
}

static
VOID
MtReleaseToFirmware(
    _In_ PMT_ADAPTER Adapter)
{
    MtWriteMcr(Adapter, MCR_WHLPCR, WHLPCR_FW_OWN_REQ_SET);
    Adapter->DriverOwn = FALSE;
}

static
NTSTATUS
MtWaitReady(
    _In_ PMT_ADAPTER Adapter,
    _In_ BOOLEAN Ready,
    _In_ ULONG TimeoutMs)
{
    ULONG Wcir = 0, Waited;

    for (Waited = 0; Waited <= TimeoutMs; Waited += 10)
    {
        if (NT_SUCCESS(MtReadMcr(Adapter, MCR_WCIR, &Wcir)) &&
            !!(Wcir & WCIR_WLAN_READY) == !!Ready)
            return STATUS_SUCCESS;
        MtSleep(10);
    }
    MtLog("WLAN_READY did not become %u within %lu ms (WCIR=%08lx)", Ready, TimeoutMs, Wcir);
    return STATUS_IO_TIMEOUT;
}

static
VOID
MtInitHif(
    _In_ PMT_ADAPTER Adapter)
{
    ULONG Whcr = 0;

    MtReadMcr(Adapter, MCR_WHCR, &Whcr);
    Whcr &= ~(WHCR_RX_ENHANCE_MODE_EN | WHCR_MAX_HIF_RX_LEN_NUM | WHCR_W_INT_CLR_CTRL);
    MtWriteMcr(Adapter, MCR_WHCR, Whcr);
    MtWriteMcr(Adapter, MCR_WHLPCR, WHLPCR_INT_EN_CLR);
}

/* Drains whatever the chip still had queued from a previous owner */
static
VOID
MtDrainRx(
    _In_ PMT_ADAPTER Adapter)
{
    ULONG Wrplr, Count;

    for (Count = 0; Count < 16; Count++)
    {
        if (!NT_SUCCESS(MtReadMcr(Adapter, MCR_WRPLR, &Wrplr)) || Wrplr == 0 || Wrplr == 0xFFFFFFFF)
            break;
        if (Wrplr & 0xFFFF)
            MtPortRead(Adapter, MCR_WRDR0, Wrplr & 0xFFFF);
        else
            MtPortRead(Adapter, MCR_WRDR1, Wrplr >> 16);
    }
    if (Count)
        MtLog("drained %lu stale RX packets", Count);
}

/* The chip may still run firmware started by Orbis or a Linux loader */
static
NTSTATUS
MtPowerOffRunningFirmware(
    _In_ PMT_ADAPTER Adapter)
{
    UCHAR Payload[4] = { 1, 0, 0, 0 };
    NTSTATUS Status;
    UCHAR Seq;

    MtLog("firmware already running (left on by the previous OS), powering WLAN off");
    MtDrainRx(Adapter);

    Status = MtSendCommand(Adapter, CMD_ID_NIC_POWER_CTRL, TRUE, Payload, sizeof(Payload), &Seq);
    if (!NT_SUCCESS(Status))
        MtLog("NIC_POWER_CTRL send failed 0x%08lx", Status);
    MtSleep(20);
    MtDrainRx(Adapter);

    Status = MtWaitReady(Adapter, FALSE, MT_READY_TIMEOUT_MS);
    MtReleaseToFirmware(Adapter);
    MtSleep(10);
    if (!NT_SUCCESS(MtAcquireDriverOwn(Adapter)))
        return STATUS_IO_TIMEOUT;
    if (!NT_SUCCESS(Status))
        return STATUS_DEVICE_BUSY;

    MtLog("WLAN powered off, restarting download");
    return STATUS_SUCCESS;
}

static
NTSTATUS
MtDownloadPatch(
    _In_ PMT_ADAPTER Adapter)
{
    UCHAR Sema[4] = { 1, 0, 0, 0 };
    ULONG Config[3];
    PUCHAR Image;
    ULONG Size, Tries;
    CHAR Date[17], Platform[5];
    UCHAR Seq, PatchStatus = 0xFF;
    NTSTATUS Status;

    {
        PCWSTR PrimaryPatch = (Adapter->ChipRevision == 0) ? MT_PATCH_E1_FILE : MT_PATCH_E2_FILE;
        PCWSTR FallbackPatch = (Adapter->ChipRevision == 0) ? MT_PATCH_E2_FILE : MT_PATCH_E1_FILE;

        Status = MtLoadFile(PrimaryPatch, &Image, &Size);
        if (!NT_SUCCESS(Status))
        {
            MtLog("M3 falling back to %ws", Ps4FwFileName(FallbackPatch));
            Status = MtLoadFile(FallbackPatch, &Image, &Size);
        }
        if (!NT_SUCCESS(Status))
            return Status;
    }
    if (Size <= MT_PATCH_HEADER_LENGTH)
    {
        ExFreePoolWithTag(Image, MT_TAG);
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    RtlCopyMemory(Date, Image, 16);
    Date[16] = 0;
    RtlCopyMemory(Platform, Image + 16, 4);
    Platform[4] = 0;
    MtLog("M3 patch file %lu bytes, built %s, platform %s, hw/sw %08lx, patch %08lx",
          Size, Date, Platform, MtGet32(Image, 20), MtGet32(Image, 24));

    for (Tries = 0; Tries < 50; Tries++)
    {
        Status = MtSendInitCommand(Adapter, INIT_CMD_PATCH_SEMA_CONTROL, MT_CMD_PACKET_TYPE_ID,
                                   Sema, sizeof(Sema), &Seq);
        if (NT_SUCCESS(Status))
            Status = MtWaitEvent(Adapter, INIT_EVENT_PATCH_SEMA_CTRL, Seq, MT_EVENT_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
        {
            MtLog("M3 patch semaphore failed 0x%08lx", Status);
            goto Exit;
        }

        PatchStatus = Adapter->RxBuffer[MT_INIT_EVT_BUFFER];
        if (PatchStatus != PATCH_STATUS_NO_SEMA_NEED_PATCH)
            break;
        MtSleep(100);
    }

    MtLog("M3 patch semaphore status %u (%s)", PatchStatus,
          PatchStatus == PATCH_STATUS_NO_NEED_TO_PATCH ? "already patched" :
          PatchStatus == PATCH_STATUS_GET_SEMA_NEED_PATCH ? "download" : "busy");
    if (PatchStatus == PATCH_STATUS_NO_NEED_TO_PATCH)
    {
        Status = STATUS_SUCCESS;
        goto Exit;
    }
    if (PatchStatus != PATCH_STATUS_GET_SEMA_NEED_PATCH)
    {
        Status = STATUS_DEVICE_BUSY;
        goto Exit;
    }

    Config[0] = MT_PATCH_ADDRESS;
    Config[1] = Size - MT_PATCH_HEADER_LENGTH;
    Config[2] = DL_MODE_ACK;
    Status = MtInitCommandResult(Adapter, INIT_CMD_PATCH_START, MT_CMD_PACKET_TYPE_ID,
                                 Config, sizeof(Config), MT_EVENT_TIMEOUT_MS, "M3 PATCH_START");
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = MtSendFirmwareData(Adapter, Image + MT_PATCH_HEADER_LENGTH, Size - MT_PATCH_HEADER_LENGTH);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = MtInitCommandResult(Adapter, INIT_CMD_PATCH_FINISH, 0, NULL, 0,
                                 MT_EVENT_TIMEOUT_MS, "M3 PATCH_FINISH");
    if (NT_SUCCESS(Status))
        MtLog("M3 ROM patch OK (%lu bytes at 0x%08x)", Size - MT_PATCH_HEADER_LENGTH, MT_PATCH_ADDRESS);

Exit:
    ExFreePoolWithTag(Image, MT_TAG);
    return Status;
}

static
NTSTATUS
MtDownloadRam(
    _In_ PMT_ADAPTER Adapter,
    _In_z_ PCWSTR FileName,
    _In_z_ PCSTR Name,
    _In_ BOOLEAN Cr4)
{
    ULONG Config[3], Start[2];
    PUCHAR Image, Tailer;
    ULONG Size, Section, Offset = 0, Address, SectionLength, DataMode;
    UCHAR FeatureSet;
    CHAR Version[11], Date[16];
    NTSTATUS Status;

    Status = MtLoadFile(FileName, &Image, &Size);
    if (!NT_SUCCESS(Status))
        return Status;

    for (Section = 0; Section < 2; Section++)
    {
        Tailer = Image + Size - 2 * MT_FW_TAILER_LENGTH + Section * MT_FW_TAILER_LENGTH;
        Address = MtGet32(Tailer, 0);
        FeatureSet = Tailer[5];
        SectionLength = MtGet32(Tailer, 32) + sizeof(ULONG);
        RtlCopyMemory(Version, Tailer + 7, 10);
        Version[10] = 0;
        RtlCopyMemory(Date, Tailer + 17, 15);
        Date[15] = 0;

        if (SectionLength > Size - 2 * MT_FW_TAILER_LENGTH - Offset)
        {
            MtLog("M4 %s section %lu length 0x%lx exceeds the file", Name, Section, SectionLength);
            Status = STATUS_INVALID_IMAGE_FORMAT;
            goto Exit;
        }

        DataMode = DL_MODE_ACK;
        if (FeatureSet & 1)
            DataMode |= DL_MODE_RESET_OPTION | (FeatureSet & DL_MODE_KEY_INDEX_MASK) | DL_MODE_ENCRYPTION;
        if (Cr4)
            DataMode |= DL_MODE_WORKING_PDA;

        MtLog("M4 %s section %lu: addr %08lx len 0x%lx mode %08lx ver %s %s",
              Name, Section, Address, SectionLength, DataMode, Version, Date);

        Config[0] = Address;
        Config[1] = SectionLength;
        Config[2] = DataMode;
        Status = MtInitCommandResult(Adapter, INIT_CMD_DOWNLOAD_CONFIG, MT_CMD_PACKET_TYPE_ID,
                                     Config, sizeof(Config), MT_EVENT_TIMEOUT_MS, "M4 DOWNLOAD_CONFIG");
        if (!NT_SUCCESS(Status))
            goto Exit;

        Status = MtSendFirmwareData(Adapter, Image + Offset, SectionLength);
        if (!NT_SUCCESS(Status))
            goto Exit;
        Offset += SectionLength;
    }

    Start[0] = Cr4 ? START_WORKING_PDA_OPTION : 0;
    Start[1] = 0;
    Status = MtInitCommandResult(Adapter, INIT_CMD_WIFI_START, 0, Start, sizeof(Start),
                                 MT_START_TIMEOUT_MS, "M4 WIFI_START");
    if (NT_SUCCESS(Status))
        MtLog("M4 %s started", Name);

Exit:
    ExFreePoolWithTag(Image, MT_TAG);
    return Status;
}

static
BOOLEAN
MtIsValidMac(
    _In_reads_(MT_ADDRESS_LENGTH) const UCHAR *Mac)
{
    ULONG Index, Or = 0, And = 0xFF;

    for (Index = 0; Index < MT_ADDRESS_LENGTH; Index++)
    {
        Or |= Mac[Index];
        And &= Mac[Index];
    }
    return Or != 0 && And != 0xFF && !(Mac[0] & 1);
}

static
NTSTATUS
MtQueryNicCapability(
    _In_ PMT_ADAPTER Adapter)
{
    UCHAR Payload[0x88];
    PUCHAR Event;
    CHAR Date[17];
    UCHAR Seq;
    NTSTATUS Status;

    /* The first command after WIFI_START is swallowed by the firmware */
    RtlZeroMemory(Payload, sizeof(Payload));
    Status = MtSendCommand(Adapter, CMD_ID_DUMMY, TRUE, NULL, 0, &Seq);
    if (!NT_SUCCESS(Status))
        MtLog("M5 dummy command failed 0x%08lx", Status);
    MtSleep(10);

    Status = MtSendCommand(Adapter, CMD_ID_GET_NIC_CAPABILITY, FALSE, Payload, sizeof(Payload), &Seq);
    if (NT_SUCCESS(Status))
        Status = MtWaitEvent(Adapter, EVENT_ID_NIC_CAPABILITY, Seq, MT_EVENT_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
    {
        MtLog("M5 NIC capability query failed 0x%08lx", Status);
        return Status;
    }

    Event = Adapter->RxBuffer + MT_EVT_BUFFER;
    Adapter->ProductId = MtGet16(Event, 0);
    Adapter->FwVersion = MtGet16(Event, 2);
    Adapter->Disable5G = (Event[6] != 0) ? TRUE : FALSE;
    RtlCopyMemory(Adapter->PermanentAddress, Event + 8, MT_ADDRESS_LENGTH);
    RtlCopyMemory(Date, Event + 20, 16);
    Date[16] = 0;
    MtLog("M5 NIC capability: product %04x fw %04x 5G=%s eeprom=%u calFail=%u/%u date %s",
          Adapter->ProductId, Adapter->FwVersion,
          Adapter->Disable5G ? "off" : "on",
          Event[7], Event[18], Event[19], Date);
    return STATUS_SUCCESS;
}

static
VOID
MtQueryEfuseRangeV2(
    _In_ PMT_ADAPTER Adapter,
    _Out_ PULONG StartAddr,
    _Out_ PULONG EndAddr)
{
    UCHAR Seq;
    NTSTATUS Status;
    USHORT EvtLen, NumElements, Idx;
    ULONG Offset, BodyMax;
    PUCHAR Event;

    *StartAddr = MT_EFUSE_DEFAULT_START;
    *EndAddr = MT_EFUSE_DEFAULT_END;

    Status = MtSendCommand(Adapter, CMD_ID_GET_NIC_CAPABILITY_V2, FALSE, NULL, 0, &Seq);
    if (!NT_SUCCESS(Status))
        return;

    Status = MtWaitEvent(Adapter, EVENT_ID_NIC_CAPABILITY_V2, Seq, MT_EVENT_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
    {
        MtLog("M5 CAPABILITY_V2 unavailable (0x%08lx), using default efuse 0x%03x..0x%03x",
              Status, MT_EFUSE_DEFAULT_START, MT_EFUSE_DEFAULT_END);
        return;
    }

    EvtLen = MtGet16(Adapter->RxBuffer, MT_EVT_LENGTH);
    if (EvtLen < (MT_EVT_BUFFER - 16) + 4 || EvtLen + 16 > MT_RX_BUFFER_SIZE)
        return;

    Event = Adapter->RxBuffer + MT_EVT_BUFFER;
    BodyMax = (ULONG)EvtLen - (MT_EVT_BUFFER - 16);
    NumElements = MtGet16(Event, 0);
    Offset = 4;

    for (Idx = 0; Idx < NumElements && Offset + 8 <= BodyMax; Idx++)
    {
        ULONG Tag = MtGet32(Event, Offset);
        ULONG Len = MtGet32(Event, Offset + 4);
        Offset += 8;
        if (Len > BodyMax - Offset)
            break;

        if (Tag == MT_TAG_CAP_TX_EFUSEADDRESS && Len >= 8)
        {
            ULONG S = MtGet32(Event, Offset);
            ULONG E = MtGet32(Event, Offset + 4);
            if (E >= S && (E - S + 1) <= MT_EFUSE_MAX_BUFFER_SIZE)
            {
                *StartAddr = S;
                *EndAddr = E;
                MtLog("M5 CAPABILITY_V2 efuse range: 0x%03lx..0x%03lx (%lu bytes)",
                      S, E, E - S + 1);
                return;
            }
        }
        Offset += Len;
    }
}

/*
 * Sends EXT_CMD_ID_EFUSE_BUFFER_MODE (0xED / 0x21) with the PS4 ALPS RF
 * calibration EEPROM image (0x03A..0x1D9 or FW-reported range) so the N9/CR4
 * TX PA and RF front-end are calibrated. Falls back to eFuse mode (SourceMode=0)
 * if the EEPROM file is absent.
 */
static
VOID
MtConfigureEfuseBufferMode(
    _In_ PMT_ADAPTER Adapter)
{
    PCWSTR PrimaryEeprom = (Adapter->ChipRevision == 0) ? MT_EEPROM_E1_FILE : MT_EEPROM_E2_FILE;
    PCWSTR FallbackEeprom = (Adapter->ChipRevision == 0) ? MT_EEPROM_E2_FILE : MT_EEPROM_E1_FILE;
    PUCHAR Eeprom = NULL, Payload = NULL;
    ULONG EepromSize = 0;
    ULONG StartAddr = MT_EFUSE_DEFAULT_START;
    ULONG EndAddr = MT_EFUSE_DEFAULT_END;
    ULONG ContentLen, PayloadLen;
    UCHAR Seq;
    NTSTATUS Status;
    BOOLEAN UseBufferMode = FALSE;

    MtQueryEfuseRangeV2(Adapter, &StartAddr, &EndAddr);
    ContentLen = EndAddr - StartAddr + 1;
    if (ContentLen == 0 || ContentLen > MT_EFUSE_MAX_BUFFER_SIZE)
    {
        StartAddr = MT_EFUSE_DEFAULT_START;
        EndAddr = MT_EFUSE_DEFAULT_END;
        ContentLen = EndAddr - StartAddr + 1;
    }

    Status = MtLoadFile(PrimaryEeprom, &Eeprom, &EepromSize);
    if (!NT_SUCCESS(Status))
        Status = MtLoadFile(FallbackEeprom, &Eeprom, &EepromSize);

    if (NT_SUCCESS(Status) && EepromSize > EndAddr)
    {
        UseBufferMode = TRUE;
    }
    else
    {
        MtLog("M5 EEPROM file missing or too short (%lu bytes); using eFuse calibration mode",
              EepromSize);
    }

    PayloadLen = 4 + ContentLen;
    Payload = MtAllocate(PayloadLen);
    if (!Payload)
    {
        if (Eeprom)
            ExFreePoolWithTag(Eeprom, MT_TAG);
        return;
    }

    RtlZeroMemory(Payload, PayloadLen);
    Payload[0] = UseBufferMode ? 1 : 0; /* ucSourceMode: 1=buffer, 0=eFuse */
    Payload[1] = 0xFF;                  /* ucCount (ignored for CmdType bit0=1) */
    Payload[2] = 0x11;                  /* ucCmdType: 0x01 | (CalTimingCtrl=1 << 4) */
    Payload[3] = 0x00;                  /* ucReserved */
    if (UseBufferMode)
        RtlCopyMemory(Payload + 4, Eeprom + StartAddr, ContentLen);

    if (Eeprom)
        ExFreePoolWithTag(Eeprom, MT_TAG);

    Status = MtSendExtCommand(Adapter, EXT_CMD_ID_EFUSE_BUFFER_MODE, FALSE,
                              Payload, PayloadLen, &Seq);
    MtFree(Payload);

    if (!NT_SUCCESS(Status))
    {
        MtLog("M5 EFUSE_BUFFER_MODE send failed 0x%08lx", Status);
        return;
    }

    Status = MtWaitEvent(Adapter, EVENT_ID_LAYER_0_EXT_MAGIC_NUM, Seq, 6000);
    if (NT_SUCCESS(Status))
    {
        MtLog("M5 EFUSE_BUFFER_MODE OK (%s, 0x%03lx..0x%03lx, %lu bytes, extEid=0x%02x)",
              UseBufferMode ? "buffer" : "efuse", StartAddr, EndAddr, ContentLen,
              Adapter->RxBuffer[MT_EVT_BUFFER - 4]);
    }
    else
    {
        MtLog("M5 EFUSE_BUFFER_MODE response timeout/err 0x%08lx (continuing)", Status);
    }
}

/* ============================================================================
 * Runtime HIF TX credits, TXD builders, post-M5 NIC bring-up, and RX draining
 * All functions below run at PASSIVE_LEVEL from the single SDIO owner thread.
 * ========================================================================== */

static
VOID
MtInitRuntimeCredits(
    _In_ PMT_ADAPTER Adapter)
{
    USHORT Counts[16];

    Adapter->TcMaxCredits[MT_TC_AC0] = MT_TC0_INIT_PAGES;
    Adapter->TcMaxCredits[MT_TC_AC1] = MT_TC1_INIT_PAGES;
    Adapter->TcMaxCredits[MT_TC_AC2] = MT_TC2_INIT_PAGES;
    Adapter->TcMaxCredits[MT_TC_AC3] = MT_TC3_INIT_PAGES;
    Adapter->TcMaxCredits[MT_TC_CPU] = MT_TC4_INIT_PAGES;

    RtlCopyMemory(Adapter->TcCredits, Adapter->TcMaxCredits, sizeof(Adapter->TcCredits));

    /* Flush any release counts accumulated during M5 capability query */
    MtReadMcrBlock(Adapter, MCR_WTQCR0, Counts, sizeof(Counts));
}

VOID
MtRefreshTxCredits(
    _In_ PMT_ADAPTER Adapter)
{
    USHORT Counts[16];
    ULONG AddAc0, AddAc1, AddAc2, AddAc3, AddCpu;

    if (!NT_SUCCESS(MtReadMcrBlock(Adapter, MCR_WTQCR0, Counts, sizeof(Counts))))
        return;

    AddAc0 = (ULONG)Counts[0] + Counts[4] + Counts[8];
    AddAc1 = (ULONG)Counts[1] + Counts[5] + Counts[9];
    AddAc2 = (ULONG)Counts[2] + Counts[6] + Counts[10];
    AddAc3 = (ULONG)Counts[3] + Counts[7] + Counts[11];
    AddCpu = (ULONG)Counts[15];

    if (AddAc0)
        Adapter->TcCredits[MT_TC_AC0] = min(Adapter->TcCredits[MT_TC_AC0] + AddAc0, Adapter->TcMaxCredits[MT_TC_AC0]);
    if (AddAc1)
        Adapter->TcCredits[MT_TC_AC1] = min(Adapter->TcCredits[MT_TC_AC1] + AddAc1, Adapter->TcMaxCredits[MT_TC_AC1]);
    if (AddAc2)
        Adapter->TcCredits[MT_TC_AC2] = min(Adapter->TcCredits[MT_TC_AC2] + AddAc2, Adapter->TcMaxCredits[MT_TC_AC2]);
    if (AddAc3)
        Adapter->TcCredits[MT_TC_AC3] = min(Adapter->TcCredits[MT_TC_AC3] + AddAc3, Adapter->TcMaxCredits[MT_TC_AC3]);
    if (AddCpu)
        Adapter->TcCredits[MT_TC_CPU] = min(Adapter->TcCredits[MT_TC_CPU] + AddCpu, Adapter->TcMaxCredits[MT_TC_CPU]);
}

static
NTSTATUS
MtAcquireTcCredit(
    _In_ PMT_ADAPTER Adapter,
    _In_ ULONG TcIndex,
    _In_ ULONG TimeoutMs)
{
    ULONGLONG Deadline;

    if (Adapter->TcCredits[TcIndex] > 0)
    {
        Adapter->TcCredits[TcIndex]--;
        return STATUS_SUCCESS;
    }

    MtRefreshTxCredits(Adapter);
    if (Adapter->TcCredits[TcIndex] > 0)
    {
        Adapter->TcCredits[TcIndex]--;
        return STATUS_SUCCESS;
    }

    if (TimeoutMs == 0)
        return STATUS_DEVICE_BUSY;

    Deadline = KeQueryInterruptTime() + (ULONGLONG)TimeoutMs * 10000ULL;
    while (Adapter->TcCredits[TcIndex] == 0)
    {
        if (Adapter->Halting || KeQueryInterruptTime() > Deadline)
            return STATUS_IO_TIMEOUT;
        MtSleep(1);
        MtRefreshTxCredits(Adapter);
    }

    Adapter->TcCredits[TcIndex]--;
    return STATUS_SUCCESS;
}

static __inline
VOID
MtRefundTcCredit(
    _In_ PMT_ADAPTER Adapter,
    _In_ ULONG TcIndex)
{
    if (Adapter->TcCredits[TcIndex] < Adapter->TcMaxCredits[TcIndex])
        Adapter->TcCredits[TcIndex]++;
}

NTSTATUS
MtSendFwCmd(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR Cid,
    _In_ BOOLEAN SetCmd,
    _In_reads_bytes_opt_(PayloadLength) const VOID *Payload,
    _In_ ULONG PayloadLength)
{
    PUCHAR Packet = Adapter->TxBuffer;
    ULONG Length = MT_CMD_HEADER_LENGTH + PayloadLength;
    UCHAR Seq;
    NTSTATUS Status;

    if (PayloadLength > MT_CMD_MAX_PAYLOAD)
        return STATUS_INVALID_PARAMETER;

    Status = MtAcquireTcCredit(Adapter, MT_TC_CPU, MT_RUNTIME_CREDIT_WAIT_MS);
    if (!NT_SUCCESS(Status))
    {
        MtLog("CMD 0x%02x failed: no TC4 credit (0x%08lx)", Cid, Status);
        return Status;
    }

    RtlZeroMemory(Packet, MT_CMD_HEADER_LENGTH);
    Seq = MtNextSeq(Adapter);
    MtPut16(Packet, 0, (USHORT)Length);
    MtPut16(Packet, 2, MT_CMD_PQ_ID);
    Packet[5] = MT_CMD_PACKET_TYPE_ID;
    Packet[7] = MT_PKT_FT_CMD;
    MtPut16(Packet, 32, (USHORT)(Length - 32));
    MtPut16(Packet, 34, MT_CMD_PQ_ID);
    Packet[36] = Cid;
    Packet[37] = MT_CMD_PACKET_TYPE_ID;
    Packet[38] = SetCmd ? 1 : 0;
    Packet[39] = Seq;
    Packet[42] = MT_S2D_INDEX_CMD_H2N_H2C;
    if (PayloadLength && Payload)
        RtlCopyMemory(Packet + MT_CMD_HEADER_LENGTH, Payload, PayloadLength);

    Status = MtPortWrite(Adapter, Packet, Length);
    if (!NT_SUCCESS(Status))
        MtRefundTcCredit(Adapter, MT_TC_CPU);
    return Status;
}

static
UCHAR
MtNextTxPid(
    _In_ PMT_ADAPTER Adapter)
{
    UCHAR Pid = Adapter->TxPid;

    if (Pid < MT_TXD_PID_MIN || Pid >= MT_TXD_PID_MAX)
        Pid = MT_TXD_PID_MIN;
    else
        Pid++;

    Adapter->TxPid = Pid;
    return Pid;
}

NTSTATUS
MtSendMgmtFrame(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLength) const UCHAR *Frame,
    _In_ ULONG FrameLength,
    _In_ UCHAR WlanIdx,
    _In_ UCHAR Band)
{
    PUCHAR Packet = Adapter->TxBuffer;
    PMT_TX_DESC Txd = (PMT_TX_DESC)Packet;
    ULONG TotalLength = MT_TXD_LONG_LENGTH + FrameLength;
    UCHAR Fc0, Subtype, Pid;
    NTSTATUS Status;

    if (FrameLength < MT_DOT11_HDR_LEN || FrameLength > MT_MAX_80211_FRAME)
        return STATUS_INVALID_PARAMETER;

    Status = MtAcquireTcCredit(Adapter, MT_TC_CPU, MT_RUNTIME_CREDIT_WAIT_MS);
    if (!NT_SUCCESS(Status))
    {
        MtLog("MGMT TX failed: no TC4 credit (0x%08lx)", Status);
        return Status;
    }

    RtlZeroMemory(Txd, sizeof(*Txd));
    Fc0 = Frame[0];
    Subtype = Fc0 & IEEE80211_FC_SUBTYPE_MASK;
    Pid = MtNextTxPid(Adapter);

    Txd->TxByteCount = (USHORT)TotalLength;
    Txd->EtherOffset = (UCHAR)((4 + MT_DOT11_HDR_LEN) >> 1);
    Txd->PortQueue = MT_TXD_PQ_BYTE(MT_TXD_PORT_MCU, MT_TXD_MCU_Q1);
    Txd->WlanIdx = WlanIdx;
    Txd->HeaderFormat = (UCHAR)(MT_TXD_FORMAT_LONG |
                                (MT_TXD_HDR_FMT_80211_NORMAL << 5) |
                                (MT_DOT11_HDR_LEN >> 1));
    Txd->OwnMac = (UCHAR)((MT_OWN_MAC_INDEX << 2) | MT_TXD_PKT_FMT_CMD);
    Txd->TypeSubType = (UCHAR)(((Fc0 & IEEE80211_FC_TYPE_MASK) << 2) |
                               ((Fc0 & IEEE80211_FC_SUBTYPE_MASK) >> 4));
    Txd->RemainingTxTime = MT_TXD_MGMT_REMAINING_TIME;
    Txd->TxCountLimit = (USHORT)((MT_TXD_DEFAULT_RETRY_LIMIT << MT_TXD_REMAINING_TX_SHIFT) |
                                 MT_TXD_SW_FORCE_TX);
    Txd->PacketId = Pid;
    Txd->TxStatus = MT_TXD_TXS_TO_MCU;

    RtlCopyMemory(Packet + MT_TXD_LONG_LENGTH, Frame, FrameLength);
    Status = MtPortWrite(Adapter, Packet, TotalLength);
    if (!NT_SUCCESS(Status))
        MtRefundTcCredit(Adapter, MT_TC_CPU);

    if ((Subtype == IEEE80211_FC0_AUTH && !Adapter->AuthTxdLogged) ||
        (Subtype == IEEE80211_FC0_ASSOC_REQ && !Adapter->AssocTxdLogged))
    {
        const ULONG *Dw = (const ULONG *)Txd;
        PCSTR Kind = (Subtype == IEEE80211_FC0_AUTH) ? "AuthReq" : "AssocReq";

        if (Subtype == IEEE80211_FC0_AUTH)
            Adapter->AuthTxdLogged = TRUE;
        else
            Adapter->AssocTxdLogged = TRUE;

        MtLog("TX %s len=%lu widx=%u band=%u pid=%u st=0x%08lx TXD=%08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx",
              Kind, FrameLength, WlanIdx, Band, Pid, Status,
              Dw[0], Dw[1], Dw[2], Dw[3], Dw[4], Dw[5], Dw[6], Dw[7]);
    }

    return Status;
}

NTSTATUS
MtSendSecurityFrame(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(EthLength) const UCHAR *EthFrame,
    _In_ ULONG EthLength,
    _In_ BOOLEAN Protected)
{
    PUCHAR Packet = Adapter->TxBuffer;
    PMT_TX_DESC Txd = (PMT_TX_DESC)Packet;
    ULONG TotalLength = MT_TXD_LONG_LENGTH + EthLength;
    UCHAR Pid;
    NTSTATUS Status;

    if (EthLength < MT_ETH_HDR_LEN || EthLength > MT_MAX_80211_FRAME)
        return STATUS_INVALID_PARAMETER;

    /* Non-blocking TC4 acquire so the worker can poll WHISR/WTQCR and retry instead of stalling */
    Status = MtAcquireTcCredit(Adapter, MT_TC_CPU, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(Txd, sizeof(*Txd));
    Pid = MtNextTxPid(Adapter);
    Txd->TxByteCount = (USHORT)TotalLength;
    Txd->EtherOffset = 8;
    Txd->PortQueue = MT_TXD_PQ_BYTE(MT_TXD_PORT_MCU, MT_TXD_MCU_Q1);
    Txd->WlanIdx = MT_AP_WLAN_INDEX;
    Txd->HeaderFormat = (UCHAR)(MT_TXD_FORMAT_LONG | MT_TXD_NON_80211_ETH_II);
    Txd->OwnMac = (UCHAR)((MT_OWN_MAC_INDEX << 2) | MT_TXD_PKT_FMT_CMD);
    Txd->RemainingTxTime = MT_TXD_MGMT_REMAINING_TIME;
    Txd->PowerOffset = MT_TXD_PWR_FIXED_RATE;
    Txd->TxCountLimit = (USHORT)((MT_TXD_DEFAULT_RETRY_LIMIT << MT_TXD_REMAINING_TX_SHIFT) |
                                 (Protected ? MT_TXD_PROTECTED_FRAME : 0));
    Txd->PacketId = Pid;
    Txd->TxStatus = MT_TXD_TXS_TO_MCU;
    Txd->FixedRate = (Adapter->ActiveBand == MT_BAND_5G) ? MT_RATE_OFDM_6M : MT_RATE_CCK_1M;

    RtlCopyMemory(Packet + MT_TXD_LONG_LENGTH, EthFrame, EthLength);
    Status = MtPortWrite(Adapter, Packet, TotalLength);
    if (!NT_SUCCESS(Status))
        MtRefundTcCredit(Adapter, MT_TC_CPU);
    MtLog("TX EAPOL len=%lu prot=%u pid=%u st=0x%08lx",
          EthLength, Protected ? 1 : 0, Pid, Status);
    return Status;
}

NTSTATUS
MtSendDataFrame(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(EthLength) const UCHAR *EthFrame,
    _In_ ULONG EthLength,
    _In_ BOOLEAN Protected)
{
    PUCHAR Packet = Adapter->TxBuffer;
    PMT_TX_DESC Txd = (PMT_TX_DESC)Packet;
    PMT_TX_DESC_APPEND Append = (PMT_TX_DESC_APPEND)(Packet + MT_TXD_LONG_LENGTH);
    ULONG TotalLength = MT_TXD_LONG_LENGTH + MT_TXD_APPEND_LENGTH + EthLength;
    NTSTATUS Status;

    if (EthLength < MT_ETH_HDR_LEN || EthLength > MT_MAX_80211_FRAME)
        return STATUS_INVALID_PARAMETER;

    Status = MtAcquireTcCredit(Adapter, MT_TC_AC1, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(Txd, MT_TXD_LONG_LENGTH + MT_TXD_APPEND_LENGTH);
    Txd->TxByteCount = (USHORT)TotalLength;
    Txd->EtherOffset = 8;
    Txd->PortQueue = MT_TXD_PQ_BYTE(MT_TXD_PORT_LMAC, MT_TXD_LMAC_AC1);
    /* In infrastructure STA mode, all frames (including ARP/DHCP broadcast) go unicast to AP */
    Txd->WlanIdx = MT_AP_WLAN_INDEX;
    Txd->HeaderFormat = (UCHAR)(MT_TXD_FORMAT_LONG | MT_TXD_NON_80211_ETH_II);
    Txd->OwnMac = (UCHAR)((MT_OWN_MAC_INDEX << 2) | MT_TXD_PKT_FMT_TXD);
    Txd->TxCountLimit = (USHORT)((MT_TXD_DEFAULT_RETRY_LIMIT << MT_TXD_REMAINING_TX_SHIFT) |
                                 (Protected ? MT_TXD_PROTECTED_FRAME : 0));

    Append->PktFlags = MT_TXD_APPEND_FLAG_CT_TXD;
    Append->BssIndex = MT_AIS_BSS_INDEX;

    RtlCopyMemory(Packet + MT_TXD_LONG_LENGTH + MT_TXD_APPEND_LENGTH, EthFrame, EthLength);
    Status = MtPortWrite(Adapter, Packet, TotalLength);
    if (!NT_SUCCESS(Status))
        MtRefundTcCredit(Adapter, MT_TC_AC1);
    return Status;
}

NTSTATUS
MtNicPostInit(
    _In_ PMT_ADAPTER Adapter)
{
    MT_CMD_BASIC_CONFIG BasicCfg;
    MT_CMD_SET_DOMAIN_INFO DomainInfo;
    MT_CMD_DBDC_SETTING DbdcCfg;
    MT_CMD_BSS_ACTIVATE BssAct;
    MT_CMD_RX_FILTER RxFilter;
    ULONG Whcr = 0;
    NTSTATUS Status;

    MtInitRuntimeCredits(Adapter);

    /* Ensure WHISR is read-to-clear and RX enhance mode stays disabled */
    if (NT_SUCCESS(MtReadMcr(Adapter, MCR_WHCR, &Whcr)))
    {
        Whcr &= ~(WHCR_W_INT_CLR_CTRL | WHCR_RX_ENHANCE_MODE_EN);
        MtWriteMcr(Adapter, MCR_WHCR, Whcr);
    }

    RtlZeroMemory(&BasicCfg, sizeof(BasicCfg));
    BasicCfg.Native80211 = 0; /* Enable HW Ethernet II <-> 802.11 header translation */
    Status = MtSendFwCmd(Adapter, CMD_ID_BASIC_CONFIG, TRUE, &BasicCfg, sizeof(BasicCfg));
    if (!NT_SUCCESS(Status))
    {
        MtLog("post-init BASIC_CONFIG failed 0x%08lx", Status);
        return Status;
    }

    {
        UCHAR KeepFullPwr[4] = { 1, 0, 0, 0 };
        NTSTATUS PwrSt = MtSendFwCmd(Adapter, CMD_ID_KEEP_FULL_PWR, TRUE,
                                     KeepFullPwr, sizeof(KeepFullPwr));
        if (!NT_SUCCESS(PwrSt))
            MtLog("post-init KEEP_FULL_PWR warning 0x%08lx", PwrSt);
    }

    RtlZeroMemory(&DomainInfo, sizeof(DomainInfo));
    DomainInfo.CountryCode = 0x5553; /* "US" */
    DomainInfo.SubBand[0].Band = MT_BAND_2G4;
    DomainInfo.SubBand[0].ChannelSpan = 1;
    DomainInfo.SubBand[0].FirstChannel = 1;
    DomainInfo.SubBand[0].NumChannels = 13;
    if (!Adapter->Disable5G)
    {
        DomainInfo.SubBand[1].Band = MT_BAND_5G;
        DomainInfo.SubBand[1].ChannelSpan = 4;
        DomainInfo.SubBand[1].FirstChannel = 36;
        DomainInfo.SubBand[1].NumChannels = 4;
        DomainInfo.SubBand[2].Band = MT_BAND_5G;
        DomainInfo.SubBand[2].ChannelSpan = 4;
        DomainInfo.SubBand[2].FirstChannel = 149;
        DomainInfo.SubBand[2].NumChannels = 5;
    }
    DomainInfo.Bw2G4 = 0; /* CONFIG_BW_20_40M */
    DomainInfo.Bw5G = 0;  /* CONFIG_BW_20_40M */
    Status = MtSendFwCmd(Adapter, CMD_ID_SET_DOMAIN_INFO, TRUE, &DomainInfo, sizeof(DomainInfo));
    if (!NT_SUCCESS(Status))
    {
        MtLog("post-init SET_DOMAIN_INFO failed 0x%08lx", Status);
        return Status;
    }

    RtlZeroMemory(&DbdcCfg, sizeof(DbdcCfg));
    Status = MtSendFwCmd(Adapter, CMD_ID_SET_DBDC_PARMS, TRUE, &DbdcCfg, sizeof(DbdcCfg));
    if (!NT_SUCCESS(Status))
    {
        MtLog("post-init SET_DBDC_PARMS failed 0x%08lx", Status);
        return Status;
    }

    RtlZeroMemory(&BssAct, sizeof(BssAct));
    BssAct.BssIndex = MT_AIS_BSS_INDEX;
    BssAct.Active = 1;
    BssAct.NetworkType = MT_NET_TYPE_AIS;
    BssAct.OwnMacIndex = MT_OWN_MAC_INDEX;
    RtlCopyMemory(BssAct.BssMacAddr, Adapter->CurrentAddress, MT_ADDRESS_LENGTH);
    BssAct.BmcWlanIndex = MT_BMC_WLAN_INDEX;
    Status = MtSendFwCmd(Adapter, CMD_ID_BSS_ACTIVATE_CTRL, TRUE, &BssAct, sizeof(BssAct));
    if (!NT_SUCCESS(Status))
    {
        MtLog("post-init BSS_ACTIVATE_CTRL failed 0x%08lx", Status);
        return Status;
    }

    RtlZeroMemory(&RxFilter, sizeof(RxFilter));
    RxFilter.Filter = MT_RX_FILTER_DEFAULT;
    Status = MtSendFwCmd(Adapter, CMD_ID_SET_RX_FILTER, TRUE, &RxFilter, sizeof(RxFilter));
    if (!NT_SUCCESS(Status))
    {
        MtLog("post-init SET_RX_FILTER failed 0x%08lx", Status);
        return Status;
    }

    MtWriteMcr(Adapter, MCR_WHIER, WHIER_DEFAULT_MASK);
    MtSleep(10);
    MtRefreshTxCredits(Adapter);

    MtLog("post-init OK: BSS 0 active, RxFilter=0x%lx, 5G=%s",
          RxFilter.Filter, Adapter->Disable5G ? "off" : "on");
    return STATUS_SUCCESS;
}

static
VOID
MtDispatchRxPacket(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(PacketLen) const UCHAR *Packet,
    _In_ ULONG PacketLen)
{
    const MT_RX_DESC *Rxd;
    ULONG Offset;
    USHORT PktTypeField, RxByteCount;
    UCHAR PktType, GroupVld, ChanRaw, Channel, Band, Rcpi = 120;
    LONG Rssi = -50;
    BOOLEAN HeaderTranslated;
    ULONG HdrPad;

    if (PacketLen < MT_RXD_BASE_LENGTH)
        return;

    Rxd = (const MT_RX_DESC *)Packet;
    RxByteCount = Rxd->RxByteCount;
    if (RxByteCount < MT_RXD_BASE_LENGTH || RxByteCount > PacketLen)
        RxByteCount = (USHORT)PacketLen;

    PktTypeField = Rxd->PktType;
    PktType = (UCHAR)((PktTypeField >> 13) & 0x07);

    /* Firmware event (SW_DEFINED with bit 0 == 0) */
    if ((PktTypeField & MT_RXD_SW_EVENT_MASK) == MT_RXD_SW_EVENT_VALUE)
    {
        if (PacketLen >= MT_EVT_BUFFER)
        {
            UCHAR Eid = Packet[MT_EVT_EID];
            ULONG PayloadLen = (RxByteCount > MT_EVT_BUFFER) ? (RxByteCount - MT_EVT_BUFFER) : 0;
            MtHandleFwEvent(Adapter, Eid, Packet + MT_EVT_BUFFER, PayloadLen);
        }
        return;
    }

    /* Compute payload offset after 16-byte RXD and optional groups: G4 -> G1 -> G2 -> G3 */
    Offset = MT_RXD_BASE_LENGTH;
    GroupVld = (UCHAR)((PktTypeField >> 9) & 0x0F);
    if (GroupVld & MT_RXD_GROUP4_BIT)
        Offset += 16;
    if (GroupVld & MT_RXD_GROUP1_BIT)
        Offset += 16;
    if (GroupVld & MT_RXD_GROUP2_BIT)
        Offset += 8;
    if (GroupVld & MT_RXD_GROUP3_BIT)
    {
        if (Offset + sizeof(MT_RX_GROUP3) <= RxByteCount)
        {
            const MT_RX_GROUP3 *G3 = (const MT_RX_GROUP3 *)(Packet + Offset);
            ULONG RcpiVal = G3->RxVector[3] & 0xFF;
            if (RcpiVal > 220)
                RcpiVal = 220;
            Rcpi = (UCHAR)RcpiVal;
            Rssi = (LONG)(RcpiVal >> 1) - 110;
        }
        Offset += sizeof(MT_RX_GROUP3);
    }

    HdrPad = (Rxd->HeaderLen & MT_RXD_HDR_OFFSET_BIT) ? 2 : 0;
    HeaderTranslated = (Rxd->HeaderLen & MT_RXD_HDR_TRAN_BIT) != 0;
    Offset += HdrPad;

    if (Offset >= RxByteCount)
        return;

    ChanRaw = Rxd->ChanFreq;
    Channel = (ChanRaw > 241) ? (UCHAR)(ChanRaw - 241) : ChanRaw;
    Band = (Channel <= 14) ? MT_BAND_2G4 : MT_BAND_5G;

    /* SW_DEFINED management frame (bit 0 == 1) */
    if ((PktTypeField & MT_RXD_SW_EVENT_MASK) == MT_RXD_SW_MGMT_VALUE)
    {
        if (!(Rxd->StatusFlag & MT_RXD_ERR_FCS))
        {
            MtHandleRxMgmt(Adapter,
                           Packet + Offset,
                           RxByteCount - Offset,
                           Channel,
                           Band,
                           Rcpi,
                           Rssi);
        }
        return;
    }

    /* Data frame */
    if (PktType == MT_RXD_PKT_TYPE_DATA)
    {
        UCHAR SecMode = (Rxd->TidSecMode >> 4) & 0x0F;

        if (Rxd->StatusFlag & MT_RXD_ERR_MASK)
        {
            if ((Rxd->StatusFlag & MT_RXD_ERR_TKIP_MIC) &&
                !(Rxd->StatusFlag & MT_RXD_ERR_FCS) &&
                Adapter->Connected)
            {
                DOT11_TKIPMIC_FAILURE_PARAMETERS MicFail;
                BOOLEAN IsDefaultKey = (Rxd->WlanIdx != MT_AP_WLAN_INDEX);
                ULONG KeyIndex = 0;

                if (IsDefaultKey)
                {
                    ULONG k;
                    for (k = 0; k < MT_MAX_GTK_KEYS; k++)
                    {
                        if (Adapter->GtkSlotUsed[k] && Adapter->GtkWlanIndex[k] == Rxd->WlanIdx)
                        {
                            KeyIndex = k;
                            break;
                        }
                    }
                }

                RtlZeroMemory(&MicFail, sizeof(MicFail));
                MicFail.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
                MicFail.Header.Revision = DOT11_TKIPMIC_FAILURE_PARAMETERS_REVISION_1;
                MicFail.Header.Size = sizeof(MicFail);
                MicFail.bDefaultKeyFailure = IsDefaultKey;
                MicFail.uKeyIndex = KeyIndex;
                RtlCopyMemory(MicFail.PeerMac, Adapter->ActiveBssid, MT_ADDRESS_LENGTH);
                MtLog("RX TKIP MIC failure (default=%u key=%lu widx=%u)",
                      IsDefaultKey ? 1 : 0, KeyIndex, Rxd->WlanIdx);
                MtIndicateStatus(Adapter, NDIS_STATUS_DOT11_TKIPMIC_FAILURE, &MicFail, sizeof(MicFail));
            }
            Adapter->RxError++;
            return;
        }

        /* Skip Null/QoS-Null and non-data frames delivered through the data path */
        if ((Rxd->StatusFlag & MT_RXD_NULL_BIT) ||
            (Rxd->StatusFlag & MT_RXD_NDATA_MASK) == MT_RXD_NDATA_VALUE)
        {
            return;
        }

        MtHandleRxData(Adapter,
                       Packet + Offset,
                       RxByteCount - Offset,
                       HeaderTranslated,
                       SecMode,
                       Channel,
                       Band,
                       Rssi);
    }
}

ULONG
MtPollHif(
    _In_ PMT_ADAPTER Adapter)
{
    ULONG Whisr = 0, Wrplr = 0;
    ULONG Processed = 0;
    ULONG Length, Port;
    NTSTATUS Status;

    if (!Adapter->HardwareReady || Adapter->Halting || Adapter->SurpriseRemoved)
        return 0;

    Status = MtReadMcr(Adapter, MCR_WHISR, &Whisr);
    if (!NT_SUCCESS(Status) || Whisr == 0xFFFFFFFF)
        return 0;

    if (Whisr & WHISR_TX_DONE_INT)
        MtRefreshTxCredits(Adapter);

    /* Skip WRPLR reads when no RX interrupt fired and no prior burst remained pending */
    if ((Whisr & (WHISR_RX0_DONE_INT | WHISR_RX1_DONE_INT)) == 0 && !Adapter->RxMorePending)
        return (Whisr & WHISR_TX_DONE_INT) ? 1 : 0;

    for (Processed = 0; Processed < 32; Processed++)
    {
        Status = MtReadMcr(Adapter, MCR_WRPLR, &Wrplr);
        if (!NT_SUCCESS(Status) || Wrplr == 0xFFFFFFFF)
        {
            /* WHISR was cleared on read, so only a later poll can find this packet */
            Adapter->RxMorePending = TRUE;
            break;
        }
        if (Wrplr == 0)
        {
            Adapter->RxMorePending = FALSE;
            break;
        }

        if (Wrplr & 0xFFFF)
        {
            Length = Wrplr & 0xFFFF;
            Port = MCR_WRDR0;
        }
        else
        {
            Length = Wrplr >> 16;
            Port = MCR_WRDR1;
        }

        if (Length == 0 || Length == 0xFFFF)
        {
            if (Adapter->BadRxLogCount++ < 16)
                MtLog("bad RX length 0x%lx (WRPLR=%08lx)", Length, Wrplr);
            Adapter->RxError++;
            Adapter->RxMorePending = FALSE;
            break;
        }

        if (Length < MT_RXD_BASE_LENGTH || Length + 8 > MT_RX_BUFFER_SIZE)
        {
            if (Adapter->BadRxLogCount++ < 16)
                MtLog("bad RX length 0x%lx (WRPLR=%08lx), draining FIFO", Length, Wrplr);
            Adapter->RxError++;
            Status = MtPortDrain(Adapter, Port, Length);
            if (!NT_SUCCESS(Status))
            {
                Adapter->RxMorePending = FALSE;
                break;
            }
            continue;
        }

        Status = MtPortRead(Adapter, Port, Length);
        if (!NT_SUCCESS(Status))
        {
            /* Packet may remain queued after WHISR was cleared on read */
            Adapter->RxMorePending = TRUE;
            break;
        }

        MtDispatchRxPacket(Adapter, Adapter->RxBuffer, Adapter->RxLength);
    }

    if (Processed >= 32)
        Adapter->RxMorePending = TRUE;

    return Processed + ((Whisr & WHISR_TX_DONE_INT) ? 1 : 0);
}

NTSTATUS
MtHardwareStart(
    _In_ PMT_ADAPTER Adapter)
{
    ULONG Wcir = 0, Whisr, Hvr = 0, Fvr = 0;
    USHORT Counts[16];
    PUCHAR Mac;
    BOOLEAN SkipDownload = FALSE;
    NTSTATUS Status, StHvr = STATUS_UNSUCCESSFUL, StFvr = STATUS_UNSUCCESSFUL;

    Adapter->TxCredits = MT_TX_INIT_CREDITS;

    /* M2: chip identification through CMD53 MCR reads */
    Status = MtReadMcr(Adapter, MCR_WCIR, &Wcir);
    if (!NT_SUCCESS(Status))
    {
        MtLog("M2 FAIL: WCIR read 0x%08lx", Status);
        return Status;
    }
    Adapter->ChipId = WCIR_CHIP_ID(Wcir);
    Adapter->ChipRevision = WCIR_REVISION(Wcir);
    MtLog("M2 WCIR=%08lx chip %04lx rev %lu POR %u WLAN_READY %u",
          Wcir, Adapter->ChipId, Adapter->ChipRevision,
          !!(Wcir & WCIR_POR_INDICATOR), !!(Wcir & WCIR_WLAN_READY));
    if (Adapter->ChipId != 0x7668)
    {
        MtLog("M2 FAIL: unexpected chip id");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Status = MtAcquireDriverOwn(Adapter);
    if (!NT_SUCCESS(Status))
    {
        MtLog("M2 FAIL: cannot take driver ownership");
        return Status;
    }
    MtInitHif(Adapter);

    if (Wcir & WCIR_WLAN_READY)
    {
        Status = MtPowerOffRunningFirmware(Adapter);
        if (Status == STATUS_DEVICE_BUSY)
        {
            MtLog("WLAN_READY stays set, reusing the running firmware");
            SkipDownload = TRUE;
        }
        else if (!NT_SUCCESS(Status))
        {
            return Status;
        }
        MtInitHif(Adapter);
    }

    /*
     * WCIR revision is 0 on both MT7668 E1 and E2 silicon; query TOP_HVR and
     * TOP_FVR via ROM INIT_CMD_ACCESS_REG to identify the true ECO (default E2).
     */
    if (!SkipDownload)
    {
        StHvr = MtReadChipReg(Adapter, MT_TOP_HVR_ADDR, &Hvr);
        if (NT_SUCCESS(StHvr))
            StFvr = MtReadChipReg(Adapter, MT_TOP_FVR_ADDR, &Fvr);
    }
    if (NT_SUCCESS(StHvr) && NT_SUCCESS(StFvr) &&
        (Hvr & 0xFF) == 0x00 && (Fvr & 0xFF) == 0x00 &&
        ((Hvr >> 8) & 0x0F) == 0x0A)
    {
        Adapter->ChipRevision = 0;
    }
    else
    {
        Adapter->ChipRevision = 1;
    }
    MtLog("M2 ECO: HVR=%08lx FVR=%08lx (st=%08lx/%08lx) -> E%lu\n",
          Hvr, Fvr, (ULONG)StHvr, (ULONG)StFvr, (ULONG)(Adapter->ChipRevision + 1));
    MtLog("M2 OK: MT7668 E%lu, driver own", Adapter->ChipRevision + 1);

    if (!SkipDownload)
    {
        /* M3: ROM patch */
        Status = MtCheckRamFiles();
        if (NT_SUCCESS(Status))
            Status = MtDownloadPatch(Adapter);
        if (!NT_SUCCESS(Status))
        {
            MtLog("M3 FAIL 0x%08lx", Status);
            MtDumpState(Adapter, "M3");
            return Status;
        }

        /* M4: N9 then CR4 RAM code, then wait for WLAN_READY */
        Status = MtDownloadRam(Adapter, MT_N9_FILE, "N9", FALSE);
        if (NT_SUCCESS(Status))
            Status = MtDownloadRam(Adapter, MT_CR4_FILE, "CR4", TRUE);
        if (NT_SUCCESS(Status))
            Status = MtWaitReady(Adapter, TRUE, MT_READY_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
        {
            MtLog("M4 FAIL 0x%08lx", Status);
            MtDumpState(Adapter, "M4");
            return Status;
        }
        MtReadMcr(Adapter, MCR_WCIR, &Wcir);
        MtLog("M4 OK: WLAN_READY (WCIR=%08lx)", Wcir);
    }
    Adapter->FirmwareRunning = TRUE;

    /* Reset the read-clear interrupt and TX count registers */
    MtReadMcr(Adapter, MCR_WHISR, &Whisr);
    MtReadMcrBlock(Adapter, MCR_WTQCR0, Counts, sizeof(Counts));
    Adapter->TxCredits = MT_TX_INIT_CREDITS;

    /* M5: MAC address from the NIC capability (eFuse) */
    Status = MtQueryNicCapability(Adapter);
    if (!NT_SUCCESS(Status))
    {
        MtDumpState(Adapter, "M5");
        return Status;
    }

    Mac = Adapter->PermanentAddress;
    if (!MtIsValidMac(Mac))
    {
        MtLog("M5 WARNING: invalid MAC %02x:%02x:%02x:%02x:%02x:%02x, using a local one",
              Mac[0], Mac[1], Mac[2], Mac[3], Mac[4], Mac[5]);
        Mac[0] = 0x02;
        Mac[1] = 0x76;
        Mac[2] = 0x68;
        Mac[3] = (UCHAR)(KeQueryInterruptTime() >> 8);
        Mac[4] = (UCHAR)(KeQueryInterruptTime() >> 16);
        Mac[5] = (UCHAR)(KeQueryInterruptTime() >> 24);
    }
    RtlCopyMemory(Adapter->CurrentAddress, Mac, MT_ADDRESS_LENGTH);
    MtLog("M5 OK: MAC %02x:%02x:%02x:%02x:%02x:%02x", Mac[0], Mac[1], Mac[2], Mac[3], Mac[4], Mac[5]);

    /* Apply PS4 ALPS RF/TX calibration EEPROM before bringing up domain/BSS */
    MtConfigureEfuseBufferMode(Adapter);

    Status = MtNicPostInit(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    Adapter->RxMorePending = TRUE;
    Adapter->HardwareReady = TRUE;
    return STATUS_SUCCESS;
}

VOID
MtHardwareStop(
    _In_ PMT_ADAPTER Adapter)
{
    if (!Adapter->SdBusOpened)
        return;

    /* Skip all SDIO I/O if the device was surprise-removed */
    if (!Adapter->SurpriseRemoved && Adapter->DriverOwn)
        MtReleaseToFirmware(Adapter);
    else
        Adapter->DriverOwn = FALSE;

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->HardwareReady = FALSE;
    NdisReleaseSpinLock(&Adapter->Lock);
    MtLog("stopped%s", Adapter->SurpriseRemoved ? " (surprise removed)" : "");
}
