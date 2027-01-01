/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     SDIO function 1 access (CMD52/CMD53) through sdbus
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#include "mt7668.h"

PVOID
MtAllocate(
    _In_ SIZE_T Size)
{
    PVOID Buffer = ExAllocatePoolWithTag(NonPagedPool, Size, MT_TAG);

    if (Buffer)
        RtlZeroMemory(Buffer, Size);
    return Buffer;
}

VOID
MtFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer)
        ExFreePoolWithTag(Buffer, MT_TAG);
}

VOID
MtSleep(
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static
NTSTATUS
MtCmd53(
    _In_ PMT_ADAPTER Adapter,
    _In_ BOOLEAN Write,
    _In_ ULONG Address,
    _In_ BOOLEAN Increment,
    _In_ PMDL Mdl,
    _In_ ULONG Length)
{
    SDBUS_REQUEST_PACKET Packet;
    SD_RW_EXTENDED_ARGUMENT Argument;
    NTSTATUS Status;
    BOOLEAN BlockMode;

    if (Adapter->SurpriseRemoved)
        return STATUS_DEVICE_REMOVED;

    if (Length == 0 || Length > MmGetMdlByteCount(Mdl))
        return STATUS_INVALID_PARAMETER;

    BlockMode = Length > MT_SDIO_BLOCK_SIZE;
    if (BlockMode && (Length % MT_SDIO_BLOCK_SIZE) != 0)
        return STATUS_INVALID_PARAMETER;

    Argument.u.AsULONG = 0;
    Argument.u.bits.Function = MT_SDIO_FUNCTION;
    Argument.u.bits.Address = Address & MT_SDIO_MAX_ADDRESS;
    Argument.u.bits.OpCode = Increment ? 1 : 0;
    Argument.u.bits.BlockMode = BlockMode ? 1 : 0;
    Argument.u.bits.WriteToDevice = Write ? 1 : 0;
    Argument.u.bits.Count = BlockMode ? Length / MT_SDIO_BLOCK_SIZE : (Length & 0x1FF);

    SD_INIT_REQUEST_PACKET(&Packet, SDRF_DEVICE_COMMAND);
    Packet.Parameters.DeviceCommand.CmdDesc.Cmd = SDCMD_IO_RW_EXTENDED;
    Packet.Parameters.DeviceCommand.CmdDesc.CmdClass = SDCC_STANDARD;
    Packet.Parameters.DeviceCommand.CmdDesc.TransferDirection = Write ? SDTD_WRITE : SDTD_READ;
    Packet.Parameters.DeviceCommand.CmdDesc.TransferType = BlockMode ? SDTT_MULTI_BLOCK_NO_CMD12 : SDTT_SINGLE_BLOCK;
    Packet.Parameters.DeviceCommand.CmdDesc.ResponseType = SDRT_5;
    Packet.Parameters.DeviceCommand.Argument = Argument.u.AsULONG;
    Packet.Parameters.DeviceCommand.Mdl = Mdl;
    Packet.Parameters.DeviceCommand.Length = Length;

    Status = SdBusSubmitRequest(Adapter->SdBus.Context, &Packet);
    if (!NT_SUCCESS(Status) && Adapter->IoErrors++ < 16)
    {
        MtLog("CMD53 %s 0x%03lx len %lu %s failed 0x%08lx",
              Write ? "write" : "read", Address, Length, BlockMode ? "block" : "byte", Status);
    }
    return Status;
}

/* 4-byte incrementing CMD53 for MCR register access */
NTSTATUS
MtReadMcr(
    _In_ PMT_ADAPTER Adapter,
    _In_ ULONG Register,
    _Out_ PULONG Value)
{
    NTSTATUS Status;

    *(volatile ULONG *)Adapter->IoBuffer = 0xFFFFFFFF;
    Status = MtCmd53(Adapter, FALSE, Register, TRUE, Adapter->IoMdl, sizeof(ULONG));
    *Value = NT_SUCCESS(Status) ? *(volatile ULONG *)Adapter->IoBuffer : 0xFFFFFFFF;
    return Status;
}

NTSTATUS
MtWriteMcr(
    _In_ PMT_ADAPTER Adapter,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    *(volatile ULONG *)Adapter->IoBuffer = Value;
    return MtCmd53(Adapter, TRUE, Register, TRUE, Adapter->IoMdl, sizeof(ULONG));
}

NTSTATUS
MtReadMcrBlock(
    _In_ PMT_ADAPTER Adapter,
    _In_ ULONG Register,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    NTSTATUS Status;

    if (Length == 0 || Length > MT_SDIO_BLOCK_SIZE)
        return STATUS_INVALID_PARAMETER;
    Status = MtCmd53(Adapter, FALSE, Register, TRUE, Adapter->IoMdl, Length);
    if (NT_SUCCESS(Status))
        RtlCopyMemory(Buffer, Adapter->IoBuffer, Length);
    else
        RtlFillMemory(Buffer, Length, 0xFF);
    return Status;
}

/* Gives up block mode when the host rejects it or after repeated failures, not after one bus error */
static
VOID
MtBlockModeFailed(
    _In_ PMT_ADAPTER Adapter,
    _In_ NTSTATUS Status)
{
    if (Status == STATUS_INVALID_PARAMETER || Status == STATUS_NOT_SUPPORTED ||
        ++Adapter->BlockModeFailures >= MT_BLOCK_MODE_MAX_FAILURES)
    {
        MtLog("switching to byte mode");
        Adapter->ByteModeOnly = TRUE;
    }
}

/*
 * Writes one PSE packet to the TX data port (fixed address MCR_WTDR1).
 * Uses the dedicated TxBuffer/TxMdl so TX never clobbers RxBuffer.
 * The packet is padded to 4 bytes and terminated with a 4-byte zero dword.
 */
NTSTATUS
MtPortWrite(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    ULONG Total, Rounded, Offset, Piece;
    NTSTATUS Status;
    PUCHAR Buffer = Adapter->TxBuffer;

    Total = ((Length + 3) & ~3UL) + sizeof(ULONG);
    if (Total > MT_TX_BUFFER_SIZE)
        return STATUS_BUFFER_OVERFLOW;

    Rounded = min((Total + MT_SDIO_BLOCK_SIZE - 1) & ~(MT_SDIO_BLOCK_SIZE - 1UL),
                  (ULONG)MT_TX_BUFFER_SIZE);
    RtlZeroMemory(Buffer + Length, Rounded - Length);
    if (Data != Buffer)
        RtlCopyMemory(Buffer, Data, Length);

    if (Total > MT_SDIO_BLOCK_SIZE && !Adapter->ByteModeOnly)
    {
        if (Rounded <= MT_TX_BUFFER_SIZE)
        {
            Status = MtCmd53(Adapter, TRUE, MCR_WTDR1, FALSE, Adapter->TxMdl, Rounded);
            if (NT_SUCCESS(Status))
            {
                Adapter->BlockModeFailures = 0;
                MtWriteMcr(Adapter, MCR_X86_WORKAROUND, 0);
                return Status;
            }
            if (Status == STATUS_DEVICE_REMOVED)
                return Status;
            MtLog("block-mode port write failed 0x%08lx", Status);
            MtBlockModeFailed(Adapter, Status);
            /* Only retry from offset 0 if rejected before touching the TX FIFO */
            if (Status != STATUS_INVALID_PARAMETER && Status != STATUS_NOT_SUPPORTED)
                return Status;
        }
    }

    for (Offset = 0; Offset < Total; Offset += Piece)
    {
        Piece = min(Total - Offset, (ULONG)MT_SDIO_BLOCK_SIZE);
        MmInitializeMdl(&Adapter->PieceMdl.Mdl, Buffer + Offset, Piece);
        MmBuildMdlForNonPagedPool(&Adapter->PieceMdl.Mdl);
        Status = MtCmd53(Adapter, TRUE, MCR_WTDR1, FALSE, &Adapter->PieceMdl.Mdl, Piece);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    return STATUS_SUCCESS;
}

/* Reads one RX packet of Length bytes (as reported by WRPLR) into RxBuffer */
NTSTATUS
MtPortRead(
    _In_ PMT_ADAPTER Adapter,
    _In_ ULONG Port,
    _In_ ULONG Length)
{
    ULONG Total, Offset, Piece;
    NTSTATUS Status;

    Total = ((Length + 3) & ~3UL) + sizeof(ULONG);
    if (Length == 0 || Total > MT_RX_BUFFER_SIZE)
        return STATUS_INVALID_BUFFER_SIZE;

    Adapter->RxLength = 0;
    if (Total > MT_SDIO_BLOCK_SIZE && !Adapter->ByteModeOnly)
    {
        ULONG Rounded = (Total + MT_SDIO_BLOCK_SIZE - 1) & ~(MT_SDIO_BLOCK_SIZE - 1UL);

        if (Rounded <= MT_RX_BUFFER_SIZE)
        {
            Status = MtCmd53(Adapter, FALSE, Port, FALSE, Adapter->RxMdl, Rounded);
            if (NT_SUCCESS(Status))
            {
                Adapter->BlockModeFailures = 0;
                Adapter->RxLength = Length;
                return Status;
            }
            if (Status == STATUS_DEVICE_REMOVED)
                return Status;
            MtLog("block-mode port read failed 0x%08lx", Status);
            MtBlockModeFailed(Adapter, Status);

            /* Fall back to byte mode if the FIFO still holds this untouched packet */
            {
                ULONG Wrplr = 0;
                ULONG CurLen;
                if (!NT_SUCCESS(MtReadMcr(Adapter, MCR_WRPLR, &Wrplr)))
                    return Status;
                CurLen = (Port == MCR_WRDR0) ? (Wrplr & 0xFFFF) : (Wrplr >> 16);
                if (CurLen != Length)
                    return Status;
            }
        }
    }

    for (Offset = 0; Offset < Total; Offset += Piece)
    {
        Piece = min(Total - Offset, (ULONG)MT_SDIO_BLOCK_SIZE);
        MmInitializeMdl(&Adapter->PieceMdl.Mdl, Adapter->RxBuffer + Offset, Piece);
        MmBuildMdlForNonPagedPool(&Adapter->PieceMdl.Mdl);
        Status = MtCmd53(Adapter, FALSE, Port, FALSE, &Adapter->PieceMdl.Mdl, Piece);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    Adapter->RxLength = Length;
    return STATUS_SUCCESS;
}

/* Drains a malformed RX packet from Port in bounded chunks so the SDIO FIFO does not lock up */
NTSTATUS
MtPortDrain(
    _In_ PMT_ADAPTER Adapter,
    _In_ ULONG Port,
    _In_ ULONG Length)
{
    ULONG Total, Remaining, Piece;
    NTSTATUS Status;

    if (Length == 0 || Length == 0xFFFF)
        return STATUS_INVALID_BUFFER_SIZE;

    Total = ((Length + 3) & ~3UL) + sizeof(ULONG);
    if (Total > 65536)
        Total = 65536;

    Adapter->RxLength = 0;
    Remaining = Total;
    while (Remaining > 0)
    {
        Piece = min(Remaining, (ULONG)MT_SDIO_BLOCK_SIZE);
        MmInitializeMdl(&Adapter->PieceMdl.Mdl, Adapter->RxBuffer, Piece);
        MmBuildMdlForNonPagedPool(&Adapter->PieceMdl.Mdl);
        Status = MtCmd53(Adapter, FALSE, Port, FALSE, &Adapter->PieceMdl.Mdl, Piece);
        if (!NT_SUCCESS(Status))
            return Status;
        Remaining -= Piece;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
MtSdioOpen(
    _In_ PMT_ADAPTER Adapter)
{
    SDBUS_INTERFACE_PARAMETERS Parameters;
    SDBUS_REQUEST_PACKET Packet;
    USHORT BlockLength = MT_SDIO_BLOCK_SIZE;
    NTSTATUS Status;

    Adapter->IoBuffer = MtAllocate(MT_IO_BUFFER_SIZE);
    Adapter->RxBuffer = MtAllocate(MT_RX_BUFFER_SIZE);
    Adapter->TxBuffer = MtAllocate(MT_TX_BUFFER_SIZE);
    if (!Adapter->IoBuffer || !Adapter->RxBuffer || !Adapter->TxBuffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    Adapter->IoMdl = IoAllocateMdl(Adapter->IoBuffer, MT_IO_BUFFER_SIZE, FALSE, FALSE, NULL);
    Adapter->RxMdl = IoAllocateMdl(Adapter->RxBuffer, MT_RX_BUFFER_SIZE, FALSE, FALSE, NULL);
    Adapter->TxMdl = IoAllocateMdl(Adapter->TxBuffer, MT_TX_BUFFER_SIZE, FALSE, FALSE, NULL);
    if (!Adapter->IoMdl || !Adapter->RxMdl || !Adapter->TxMdl)
        return STATUS_INSUFFICIENT_RESOURCES;
    MmBuildMdlForNonPagedPool(Adapter->IoMdl);
    MmBuildMdlForNonPagedPool(Adapter->RxMdl);
    MmBuildMdlForNonPagedPool(Adapter->TxMdl);

    Status = SdBusOpenInterface(Adapter->PhysicalDeviceObject,
                                &Adapter->SdBus,
                                sizeof(SDBUS_INTERFACE_STANDARD),
                                SDBUS_INTERFACE_VERSION);
    if (!NT_SUCCESS(Status))
    {
        MtLog("SdBusOpenInterface failed 0x%08lx", Status);
        return Status;
    }
    Adapter->SdBusOpened = TRUE;

    /* No card interrupt: the PS4 SDHCI interrupt is not routed, we poll */
    RtlZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.Size = sizeof(Parameters);
    Parameters.TargetObject = Adapter->LowerDeviceObject
                              ? Adapter->LowerDeviceObject
                              : Adapter->PhysicalDeviceObject;
    Parameters.DeviceGeneratesInterrupts = FALSE;
    Status = Adapter->SdBus.InitializeInterface(Adapter->SdBus.Context, &Parameters);
    if (!NT_SUCCESS(Status))
    {
        MtLog("SDIO function 1 enable failed 0x%08lx", Status);
        return Status;
    }

    SD_INIT_REQUEST_PACKET(&Packet, SDRF_SET_PROPERTY);
    Packet.Parameters.GetSetProperty.Property = SDP_FUNCTION_BLOCK_LENGTH;
    Packet.Parameters.GetSetProperty.Buffer = &BlockLength;
    Packet.Parameters.GetSetProperty.Length = sizeof(BlockLength);
    Status = SdBusSubmitRequest(Adapter->SdBus.Context, &Packet);
    if (!NT_SUCCESS(Status))
    {
        MtLog("setting the block length failed 0x%08lx, byte mode only", Status);
        Adapter->ByteModeOnly = TRUE;
        Status = STATUS_SUCCESS;
    }

    MtLog("SDIO function 1 enabled, block %u, %s", BlockLength,
          Adapter->ByteModeOnly ? "byte mode only" : "block mode allowed");
    return Status;
}

VOID
MtSdioClose(
    _In_ PMT_ADAPTER Adapter)
{
    if (Adapter->SdBusOpened && Adapter->SdBus.InterfaceDereference)
        Adapter->SdBus.InterfaceDereference(Adapter->SdBus.Context);
    Adapter->SdBusOpened = FALSE;

    if (Adapter->IoMdl)
        IoFreeMdl(Adapter->IoMdl);
    if (Adapter->RxMdl)
        IoFreeMdl(Adapter->RxMdl);
    if (Adapter->TxMdl)
        IoFreeMdl(Adapter->TxMdl);
    Adapter->IoMdl = NULL;
    Adapter->RxMdl = NULL;
    Adapter->TxMdl = NULL;
    MtFree(Adapter->IoBuffer);
    MtFree(Adapter->RxBuffer);
    MtFree(Adapter->TxBuffer);
    Adapter->IoBuffer = NULL;
    Adapter->RxBuffer = NULL;
    Adapter->TxBuffer = NULL;
}
