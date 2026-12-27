/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Bluetooth transport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     MT7668 SDIO Function 2 hardware I/O, framing, WMT init, and worker
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#include "btmtksdio.h"

static
VOID
BtMtkSleepMs(
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static
NTSTATUS
BtMtkSdioProperty(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ BOOLEAN Write,
    _In_ SDBUS_PROPERTY Property,
    _Inout_updates_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    SDBUS_REQUEST_PACKET Packet;

    SD_INIT_REQUEST_PACKET(&Packet, Write ? SDRF_SET_PROPERTY : SDRF_GET_PROPERTY);
    Packet.Parameters.GetSetProperty.Property = Property;
    Packet.Parameters.GetSetProperty.Buffer = Buffer;
    Packet.Parameters.GetSetProperty.Length = Length;
    return SdBusSubmitRequest(FdoExt->SdBus.Context, &Packet);
}

static
NTSTATUS
BtMtkCmd53(
    _In_ PBTMTK_FDO_EXT FdoExt,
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

    if (FdoExt->SurpriseRemoved)
        return STATUS_DEVICE_REMOVED;

    if (Length == 0 || Length > MmGetMdlByteCount(Mdl))
        return STATUS_INVALID_PARAMETER;

    BlockMode = (Length > BTMTK_SDIO_BLOCK_SIZE);
    if (BlockMode && (Length % BTMTK_SDIO_BLOCK_SIZE) != 0)
        return STATUS_INVALID_PARAMETER;

    Argument.u.AsULONG = 0;
    Argument.u.bits.Function = FdoExt->FunctionNumber;
    Argument.u.bits.Address = Address & BTMTK_SDIO_MAX_ADDRESS;
    Argument.u.bits.OpCode = Increment ? 1 : 0;
    Argument.u.bits.BlockMode = BlockMode ? 1 : 0;
    Argument.u.bits.WriteToDevice = Write ? 1 : 0;
    Argument.u.bits.Count = BlockMode ? (Length / BTMTK_SDIO_BLOCK_SIZE) : (Length & 0x1FF);

    SD_INIT_REQUEST_PACKET(&Packet, SDRF_DEVICE_COMMAND);
    Packet.Parameters.DeviceCommand.CmdDesc.Cmd = SDCMD_IO_RW_EXTENDED;
    Packet.Parameters.DeviceCommand.CmdDesc.CmdClass = SDCC_STANDARD;
    Packet.Parameters.DeviceCommand.CmdDesc.TransferDirection = Write ? SDTD_WRITE : SDTD_READ;
    Packet.Parameters.DeviceCommand.CmdDesc.TransferType =
        BlockMode ? SDTT_MULTI_BLOCK_NO_CMD12 : SDTT_SINGLE_BLOCK;
    Packet.Parameters.DeviceCommand.CmdDesc.ResponseType = SDRT_5;
    Packet.Parameters.DeviceCommand.Argument = Argument.u.AsULONG;
    Packet.Parameters.DeviceCommand.Mdl = Mdl;
    Packet.Parameters.DeviceCommand.Length = Length;

    Status = SdBusSubmitRequest(FdoExt->SdBus.Context, &Packet);
    if (!NT_SUCCESS(Status) && FdoExt->IoErrors++ < 16)
    {
        DPRINT1("btmtksdio: CMD53 %s reg 0x%02lx len %lu %s failed 0x%08lx\n",
                Write ? "write" : "read", Address, Length,
                BlockMode ? "block" : "byte", Status);
    }
    return Status;
}

static
NTSTATUS
BtMtkReadReg32(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ ULONG Register,
    _Out_ PULONG Value)
{
    NTSTATUS Status;

    *(volatile ULONG *)FdoExt->RegBuffer = 0xFFFFFFFFUL;
    Status = BtMtkCmd53(FdoExt, FALSE, Register, TRUE, FdoExt->RegMdl, sizeof(ULONG));
    *Value = NT_SUCCESS(Status) ? *(volatile ULONG *)FdoExt->RegBuffer : 0xFFFFFFFFUL;
    return Status;
}

static
NTSTATUS
BtMtkWriteReg32(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    *(volatile ULONG *)FdoExt->RegBuffer = Value;
    return BtMtkCmd53(FdoExt, TRUE, Register, TRUE, FdoExt->RegMdl, sizeof(ULONG));
}

/* Gives up block mode when the host rejects it or after repeated failures, not after one bus error */
static
VOID
BtMtkBlockModeFailed(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ NTSTATUS Status)
{
    if (Status == STATUS_INVALID_PARAMETER || Status == STATUS_NOT_SUPPORTED ||
        ++FdoExt->BlockModeFailures >= BTMTK_BLOCK_MODE_MAX_FAILURES)
    {
        DPRINT1("btmtksdio: switching to byte mode\n");
        FdoExt->ByteModeOnly = TRUE;
    }
}

static
NTSTATUS
BtMtkFifoRead(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ ULONG Register,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length)
{
    ULONG Offset = 0;
    NTSTATUS Status;

    if (Length == 0 || Length > BTMTK_RX_BUFFER_SIZE)
        return STATUS_INVALID_PARAMETER;

    /* Bulk block-mode transfer matching Linux sdio_readsb when Length > block size */
    if (Length > BTMTK_SDIO_BLOCK_SIZE && !FdoExt->ByteModeOnly)
    {
        ULONG FullBlocks = (Length / BTMTK_SDIO_BLOCK_SIZE) * BTMTK_SDIO_BLOCK_SIZE;

        if (FullBlocks > BTMTK_SDIO_BLOCK_SIZE)
        {
            MmInitializeMdl(&FdoExt->PieceMdl.Mdl, Buffer, FullBlocks);
            MmBuildMdlForNonPagedPool(&FdoExt->PieceMdl.Mdl);
            Status = BtMtkCmd53(FdoExt, FALSE, Register, FALSE, &FdoExt->PieceMdl.Mdl, FullBlocks);
            if (NT_SUCCESS(Status))
            {
                FdoExt->BlockModeFailures = 0;
                Offset = FullBlocks;
            }
            else
            {
                ULONG Crplr = 0;

                if (Status == STATUS_DEVICE_REMOVED)
                    return Status;

                DPRINT1("btmtksdio: block-mode RX failed 0x%08lx\n", Status);
                BtMtkBlockModeFailed(FdoExt, Status);

                /*
                 * If the RX FIFO still advertises the exact untouched packet length,
                 * fall through and recover the packet in byte mode instead of dropping it.
                 */
                if (!NT_SUCCESS(BtMtkReadReg32(FdoExt, MTK_REG_CRPLR, &Crplr)) ||
                    ((Crplr & MTK_RX_PKT_LEN_MASK) >> MTK_RX_PKT_LEN_SHIFT) != Length)
                {
                    return Status;
                }
            }
        }
    }

    while (Offset < Length)
    {
        ULONG Piece = min(Length - Offset, (ULONG)BTMTK_SDIO_BLOCK_SIZE);

        MmInitializeMdl(&FdoExt->PieceMdl.Mdl, Buffer + Offset, Piece);
        MmBuildMdlForNonPagedPool(&FdoExt->PieceMdl.Mdl);
        Status = BtMtkCmd53(FdoExt, FALSE, Register, FALSE, &FdoExt->PieceMdl.Mdl, Piece);
        if (!NT_SUCCESS(Status))
            return Status;
        Offset += Piece;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
BtMtkFifoWrite(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ ULONG Register,
    _In_reads_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length)
{
    ULONG Offset = 0;
    NTSTATUS Status;

    if (Length == 0 || Length > BTMTK_TX_BUFFER_SIZE)
        return STATUS_INVALID_PARAMETER;

    if (Length > BTMTK_SDIO_BLOCK_SIZE &&
        (Length % BTMTK_SDIO_BLOCK_SIZE) == 0 &&
        !FdoExt->ByteModeOnly)
    {
        MmInitializeMdl(&FdoExt->PieceMdl.Mdl, Buffer, Length);
        MmBuildMdlForNonPagedPool(&FdoExt->PieceMdl.Mdl);
        Status = BtMtkCmd53(FdoExt, TRUE, Register, FALSE, &FdoExt->PieceMdl.Mdl, Length);
        if (NT_SUCCESS(Status))
        {
            FdoExt->BlockModeFailures = 0;
            return STATUS_SUCCESS;
        }

        if (Status == STATUS_DEVICE_REMOVED)
            return Status;

        DPRINT1("btmtksdio: block-mode TX failed 0x%08lx\n", Status);
        BtMtkBlockModeFailed(FdoExt, Status);
        /* Only retry immediately if rejected before touching the TX FIFO */
        if (Status != STATUS_INVALID_PARAMETER && Status != STATUS_NOT_SUPPORTED)
            return Status;
    }

    while (Offset < Length)
    {
        ULONG Piece = min(Length - Offset, (ULONG)BTMTK_SDIO_BLOCK_SIZE);

        MmInitializeMdl(&FdoExt->PieceMdl.Mdl, Buffer + Offset, Piece);
        MmBuildMdlForNonPagedPool(&FdoExt->PieceMdl.Mdl);
        Status = BtMtkCmd53(FdoExt, TRUE, Register, FALSE, &FdoExt->PieceMdl.Mdl, Piece);
        if (!NT_SUCCESS(Status))
            return Status;
        Offset += Piece;
    }

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
BtMtkSdioCardInterrupt(
    _In_ PVOID CallbackRoutineContext,
    _In_ ULONG InterruptType)
{
    PBTMTK_FDO_EXT FdoExt = (PBTMTK_FDO_EXT)CallbackRoutineContext;

    UNREFERENCED_PARAMETER(InterruptType);

    /* Never perform blocking SDIO I/O in the bus IRQ callback; wake worker instead */
    InterlockedExchange(&FdoExt->IrqPending, 1);
    KeSetEvent(&FdoExt->WorkerEvent, IO_NO_INCREMENT, FALSE);
}

static
NTSTATUS
BtMtkTxPacket(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ PBTMTK_PACKET Packet)
{
    ULONG FrameLen = sizeof(MTK_SDIO_HDR) + Packet->Length;
    ULONG PaddedLen = (FrameLen + BTMTK_SDIO_BLOCK_SIZE - 1) & ~(ULONG)(BTMTK_SDIO_BLOCK_SIZE - 1);
    PMTK_SDIO_HDR Hdr = (PMTK_SDIO_HDR)FdoExt->TxBuffer;
    NTSTATUS Status;

    if (PaddedLen > BTMTK_TX_BUFFER_SIZE)
        return STATUS_BUFFER_OVERFLOW;

    Hdr->Length = (USHORT)FrameLen;
    Hdr->Reserved = 0;
    Hdr->BtType = Packet->Type;
    RtlCopyMemory(FdoExt->TxBuffer + sizeof(MTK_SDIO_HDR), Packet->Data, Packet->Length);
    if (PaddedLen > FrameLen)
        RtlZeroMemory(FdoExt->TxBuffer + FrameLen, PaddedLen - FrameLen);

    FdoExt->HwTxReady = FALSE;
    Status = BtMtkFifoWrite(FdoExt, MTK_REG_CTDR, FdoExt->TxBuffer, PaddedLen);
    if (!NT_SUCCESS(Status))
        FdoExt->HwTxReady = TRUE;
    return Status;
}

static
BOOLEAN
BtMtkTryCompleteInternalWait(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ UCHAR BtType,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG Length)
{
    KIRQL OldIrql;
    BOOLEAN Matched = FALSE;

    if (BtType != BTMTK_PKT_EVENT || Length < sizeof(MTK_HCI_EVT_HDR))
        return FALSE;

    KeAcquireSpinLock(&FdoExt->WaitLock, &OldIrql);
    if (FdoExt->WaitMode == BtMtkWaitWmtEvent &&
        Payload[0] == BTMTK_HCI_EV_WMT)
    {
        /*
         * A late response to a command that already timed out must not complete
         * the wait for the next one. Short events are left to the waiter to reject.
         */
        if (Length < sizeof(MTK_HCI_WMT_EVT) ||
            ((const MTK_HCI_WMT_EVT *)Payload)->WmtHdr.Op == FdoExt->WaitOpcode)
        {
            Matched = TRUE;
        }
        else
        {
            DPRINT1("btmtksdio: ignoring stale WMT op 0x%02x while waiting for 0x%02x\n",
                    ((const MTK_HCI_WMT_EVT *)Payload)->WmtHdr.Op, FdoExt->WaitOpcode);
        }
    }
    else if (FdoExt->WaitMode == BtMtkWaitCmdComplete &&
             Payload[0] == BTMTK_HCI_EV_CMD_COMPLETE &&
             Length >= 5)
    {
        USHORT Opcode = (USHORT)Payload[3] | ((USHORT)Payload[4] << 8);

        if (Opcode == FdoExt->WaitOpcode)
            Matched = TRUE;
    }

    if (Matched)
    {
        ULONG CopyLen = min(Length, (ULONG)sizeof(FdoExt->WaitResponse));

        RtlCopyMemory(FdoExt->WaitResponse, Payload, CopyLen);
        FdoExt->WaitResponseLen = CopyLen;
        FdoExt->WaitCompleted = TRUE;
        FdoExt->WaitMode = BtMtkWaitNone;
        KeSetEvent(&FdoExt->WaitEvent, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&FdoExt->WaitLock, OldIrql);

    return Matched;
}

static
NTSTATUS
BtMtkRxPacket(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ ULONG RxSize)
{
    PMTK_SDIO_HDR Hdr;
    const UCHAR *Payload;
    ULONG PayloadLen;
    ULONG ExactLen;
    NTSTATUS Status;

    if (RxSize == 0)
        return STATUS_SUCCESS;

    if (RxSize > BTMTK_RX_BUFFER_SIZE)
    {
        ULONG Remaining = RxSize;

        DPRINT1("btmtksdio: oversized RX packet %lu bytes, draining\n", RxSize);
        while (Remaining > 0)
        {
            ULONG Chunk = min(Remaining, (ULONG)BTMTK_RX_BUFFER_SIZE);

            Status = BtMtkFifoRead(FdoExt, MTK_REG_CRDR, FdoExt->RxBuffer, Chunk);
            if (!NT_SUCCESS(Status))
                return Status;
            Remaining -= Chunk;
        }
        return STATUS_BUFFER_OVERFLOW;
    }

    Status = BtMtkFifoRead(FdoExt, MTK_REG_CRDR, FdoExt->RxBuffer, RxSize);
    if (!NT_SUCCESS(Status))
        return Status;

    if (RxSize < sizeof(MTK_SDIO_HDR))
        return STATUS_DATA_ERROR;

    Hdr = (PMTK_SDIO_HDR)FdoExt->RxBuffer;
    if (Hdr->Length != RxSize)
    {
        DPRINT1("btmtksdio: RX header length mismatch (hdr=%u crplr=%lu)\n",
                Hdr->Length, RxSize);
        return STATUS_DATA_ERROR;
    }

    Payload = FdoExt->RxBuffer + sizeof(MTK_SDIO_HDR);
    PayloadLen = RxSize - sizeof(MTK_SDIO_HDR);

    /* Strip trailing SDIO 4-byte alignment padding using exact HCI packet header lengths */
    switch (Hdr->BtType)
    {
        case BTMTK_PKT_EVENT:
            if (PayloadLen < 2)
                return STATUS_DATA_ERROR;
            ExactLen = 2UL + Payload[1];
            break;

        case BTMTK_PKT_ACL:
            if (PayloadLen < 4)
                return STATUS_DATA_ERROR;
            ExactLen = 4UL + ((ULONG)Payload[2] | ((ULONG)Payload[3] << 8));
            break;

        case BTMTK_PKT_SCO:
            /* SCO is not supported (ScoSupportNone) */
            return STATUS_SUCCESS;

        default:
            DPRINT1("btmtksdio: unknown RX packet type 0x%02x (len=%lu)\n",
                    Hdr->BtType, PayloadLen);
            return STATUS_DATA_ERROR;
    }

    if (ExactLen > PayloadLen)
    {
        DPRINT1("btmtksdio: truncated RX type 0x%02x (exact=%lu avail=%lu)\n",
                Hdr->BtType, ExactLen, PayloadLen);
        return STATUS_DATA_ERROR;
    }

    /* Route WMT / init events to synchronous waiter before exposing radio to BTHMINI */
    if (BtMtkTryCompleteInternalWait(FdoExt, Hdr->BtType, Payload, ExactLen))
        return STATUS_SUCCESS;

    if (FdoExt->RadioReady)
        BtMtkDeliverRxPacket(FdoExt, Hdr->BtType, Payload, ExactLen);

    return STATUS_SUCCESS;
}

static
PBTMTK_PACKET
BtMtkDequeueTxPacket(
    _In_ PBTMTK_FDO_EXT FdoExt)
{
    PBTMTK_PACKET Packet = NULL;
    KIRQL OldIrql;

    KeAcquireSpinLock(&FdoExt->TxLock, &OldIrql);
    if (!IsListEmpty(&FdoExt->TxQueue))
    {
        Packet = CONTAINING_RECORD(RemoveHeadList(&FdoExt->TxQueue), BTMTK_PACKET, Link);
        FdoExt->TxQueueCount--;
    }
    KeReleaseSpinLock(&FdoExt->TxLock, OldIrql);
    return Packet;
}

static
VOID
BtMtkRequeueTxHead(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ PBTMTK_PACKET Packet)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&FdoExt->TxLock, &OldIrql);
    InsertHeadList(&FdoExt->TxQueue, &Packet->Link);
    FdoExt->TxQueueCount++;
    KeReleaseSpinLock(&FdoExt->TxLock, OldIrql);
}

static
VOID
BtMtkFlushTxQueue(
    _In_ PBTMTK_FDO_EXT FdoExt)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&FdoExt->TxLock, &OldIrql);
    while (!IsListEmpty(&FdoExt->TxQueue))
    {
        PBTMTK_PACKET Packet = CONTAINING_RECORD(RemoveHeadList(&FdoExt->TxQueue),
                                                 BTMTK_PACKET, Link);
        FdoExt->TxQueueCount--;
        ExFreePoolWithTag(Packet, BTMTK_TAG);
    }
    KeReleaseSpinLock(&FdoExt->TxLock, OldIrql);
}

/* Returns TRUE if there was any RX or TX activity */
static
BOOLEAN
BtMtkServiceChip(
    _In_ PBTMTK_FDO_EXT FdoExt)
{
    BOOLEAN NeedAck;
    BOOLEAN StatusRead = FALSE;
    BOOLEAN Activity = FALSE;
    BOOLEAN TxSent;
    BOOLEAN TxFailed;
    ULONG IntStatus = 0;
    ULONG Iterations = 0;
    ULONG BusyPolls = 0;
    NTSTATUS Status;

    NeedAck = (InterlockedExchange(&FdoExt->IrqPending, 0) != 0);

    if (!FdoExt->SurpriseRemoved)
    {
        /*
         * A timed poll usually finds nothing to do. Look at CHISR alone first so
         * it costs one bus transfer instead of also toggling the interrupt enable.
         */
        if (!NeedAck && (!FdoExt->HwTxReady || FdoExt->TxQueueCount == 0))
        {
            Status = BtMtkReadReg32(FdoExt, MTK_REG_CHISR, &IntStatus);
            if (!NT_SUCCESS(Status) || IntStatus == 0)
                return FALSE;
            StatusRead = TRUE;
        }

        BtMtkWriteReg32(FdoExt, MTK_REG_CHLPCR, MTK_C_INT_EN_CLR);

        for (;;)
        {
            TxSent = FALSE;
            TxFailed = FALSE;

            if (!StatusRead)
            {
                Status = BtMtkReadReg32(FdoExt, MTK_REG_CHISR, &IntStatus);
                if (!NT_SUCCESS(Status))
                    break;
            }
            StatusRead = FALSE;

            /* Acknowledge CHISR (W1C) immediately before RX/TX to avoid losing new interrupts */
            if (IntStatus != 0)
                BtMtkWriteReg32(FdoExt, MTK_REG_CHISR, IntStatus);

            IntStatus &= MTK_INT_MASK;

            if (IntStatus & MTK_TX_EMPTY)
                FdoExt->HwTxReady = TRUE;
            else if (IntStatus & MTK_TX_FIFO_OVERFLOW)
                DPRINT1("btmtksdio: TX FIFO overflow (CHISR=0x%04lx)\n", IntStatus);

            if (FdoExt->HwTxReady)
            {
                PBTMTK_PACKET Packet = BtMtkDequeueTxPacket(FdoExt);

                if (Packet)
                {
                    ASSERT(Packet->TxAttempts < BTMTK_MAX_TX_ATTEMPTS);
                    Packet->TxAttempts++;
                    Status = BtMtkTxPacket(FdoExt, Packet);
                    if (NT_SUCCESS(Status))
                    {
                        ExFreePoolWithTag(Packet, BTMTK_TAG);
                        TxSent = TRUE;
                    }
                    else if (!FdoExt->SurpriseRemoved &&
                             Status != STATUS_DEVICE_REMOVED &&
                             Packet->TxAttempts < BTMTK_MAX_TX_ATTEMPTS)
                    {
                        TxFailed = TRUE;
                        BtMtkRequeueTxHead(FdoExt, Packet);
                    }
                    else
                    {
                        TxFailed = TRUE;
                        DPRINT1("btmtksdio: TX type 0x%02x dropped after %u attempts (0x%08lx)\n",
                                Packet->Type, Packet->TxAttempts, Status);
                        ExFreePoolWithTag(Packet, BTMTK_TAG);
                    }
                }
            }

            if (IntStatus & MTK_RX_DONE_INT)
            {
                ULONG Crplr = 0;

                Status = BtMtkReadReg32(FdoExt, MTK_REG_CRPLR, &Crplr);
                if (NT_SUCCESS(Status))
                {
                    ULONG RxSize = (Crplr & MTK_RX_PKT_LEN_MASK) >> MTK_RX_PKT_LEN_SHIFT;

                    BtMtkRxPacket(FdoExt, RxSize);
                }
            }

            if (FdoExt->StopWorker || FdoExt->SurpriseRemoved)
                break;

            /* Check CHISR again after a TX: TX_EMPTY or the response may already be up */
            if (IntStatus != 0 || TxSent)
            {
                Activity = TRUE;
                BusyPolls = 0;
                if (++Iterations >= 64)
                    break;
                continue;
            }

            /*
             * Busy poll only for the TX completion or init response that follows
             * a transfer from this call, so a silent chip cannot burn CPU time.
             */
            if (!Activity || TxFailed ||
                (FdoExt->HwTxReady && FdoExt->WaitMode == BtMtkWaitNone) ||
                BusyPolls++ >= BTMTK_BUSY_POLLS)
            {
                break;
            }
            KeStallExecutionProcessor(BTMTK_BUSY_POLL_US);
        }

        if (!FdoExt->SurpriseRemoved && !FdoExt->StopWorker)
            BtMtkWriteReg32(FdoExt, MTK_REG_CHLPCR, MTK_C_INT_EN_SET);
    }

    if (NeedAck && FdoExt->InterruptRegistered && FdoExt->SdBus.AcknowledgeInterrupt)
        FdoExt->SdBus.AcknowledgeInterrupt(FdoExt->SdBus.Context);
    return Activity;
}

static
VOID
NTAPI
BtMtkWorkerThread(
    _In_ PVOID StartContext)
{
    PBTMTK_FDO_EXT FdoExt = (PBTMTK_FDO_EXT)StartContext;
    ULONG RecentPasses = 0;

    while (!FdoExt->StopWorker)
    {
        LARGE_INTEGER Timeout;
        ULONG WaitMs;

        if (BtMtkServiceChip(FdoExt))
            RecentPasses = BTMTK_RECENT_PASSES;
        else if (RecentPasses > 0)
            RecentPasses--;

        if (FdoExt->StopWorker)
            break;

        /*
         * Poll fast while an init command or TX packet is in flight, so firmware
         * upload completes quickly even on polled SDHCI controllers (e.g. PS4
         * Baikal SDHCI), moderately after recent traffic, and slowly when idle.
         */
        if (FdoExt->WaitMode != BtMtkWaitNone ||
            !FdoExt->HwTxReady ||
            FdoExt->TxQueueCount > 0)
        {
            WaitMs = BTMTK_WAIT_ACTIVE_MS;
        }
        else if (RecentPasses > 0)
        {
            WaitMs = BTMTK_WAIT_RECENT_MS;
        }
        else
        {
            WaitMs = BTMTK_WAIT_IDLE_MS;
        }

        Timeout.QuadPart = -10000LL * (LONGLONG)WaitMs;
        KeWaitForSingleObject(&FdoExt->WorkerEvent, Executive, KernelMode, FALSE, &Timeout);
    }

    if (InterlockedExchange(&FdoExt->IrqPending, 0) != 0 &&
        FdoExt->InterruptRegistered &&
        FdoExt->SdBus.AcknowledgeInterrupt)
    {
        FdoExt->SdBus.AcknowledgeInterrupt(FdoExt->SdBus.Context);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
BtMtkEnqueueTxPacket(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ UCHAR BtType,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ BOOLEAN BypassReadyCheck)
{
    PBTMTK_PACKET Packet;
    KIRQL OldIrql;

    if (FdoExt->SurpriseRemoved || FdoExt->StopWorker)
        return STATUS_DEVICE_REMOVED;

    /* BtMtkHwStop still has to send the power-down command during removal */
    if (!BypassReadyCheck && FdoExt->Removing)
        return STATUS_DEVICE_REMOVED;

    if (!BypassReadyCheck && !FdoExt->RadioReady)
        return STATUS_DEVICE_NOT_READY;

    if (Length == 0 || Length > BTMTK_MAX_TX_PAYLOAD)
        return STATUS_INVALID_PARAMETER;

    Packet = ExAllocatePoolWithTag(NonPagedPool,
                                   FIELD_OFFSET(BTMTK_PACKET, Data) + Length,
                                   BTMTK_TAG);
    if (!Packet)
        return STATUS_INSUFFICIENT_RESOURCES;

    Packet->Type = BtType;
    Packet->TxAttempts = 0;
    Packet->Length = Length;
    RtlCopyMemory(Packet->Data, Data, Length);

    KeAcquireSpinLock(&FdoExt->TxLock, &OldIrql);
    if (FdoExt->StopWorker)
    {
        /* BtMtkHwStop may already have flushed the queue */
        KeReleaseSpinLock(&FdoExt->TxLock, OldIrql);
        ExFreePoolWithTag(Packet, BTMTK_TAG);
        return STATUS_DEVICE_REMOVED;
    }
    if (FdoExt->TxQueueCount >= BTMTK_MAX_QUEUED_TX)
    {
        KeReleaseSpinLock(&FdoExt->TxLock, OldIrql);
        ExFreePoolWithTag(Packet, BTMTK_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    InsertTailList(&FdoExt->TxQueue, &Packet->Link);
    FdoExt->TxQueueCount++;
    KeReleaseSpinLock(&FdoExt->TxLock, OldIrql);

    KeSetEvent(&FdoExt->WorkerEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

static
NTSTATUS
BtMtkSendWmtSync(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ UCHAR Op,
    _In_ UCHAR Flag,
    _In_reads_bytes_opt_(DataLen) const VOID *Data,
    _In_ USHORT DataLen,
    _Out_opt_ PULONG WmtStatusOut,
    _Out_opt_ PUCHAR RawFlagOut,
    _In_ ULONG TimeoutMs)
{
    UCHAR CmdBuf[sizeof(MTK_HCI_CMD_HDR) + sizeof(MTK_WMT_HDR) + BTMTK_PATCH_CHUNK_SIZE];
    PMTK_HCI_CMD_HDR HciHdr;
    PMTK_WMT_HDR WmtHdr;
    ULONG Hlen = sizeof(MTK_WMT_HDR) + DataLen;
    LARGE_INTEGER Timeout;
    KIRQL OldIrql;
    UCHAR RespBuf[260];
    ULONG RespLen = 0;
    PMTK_HCI_WMT_EVT WmtEvt;
    ULONG WmtStatus = BTMTK_WMT_INVALID;
    NTSTATUS Status;

    if (WmtStatusOut)
        *WmtStatusOut = BTMTK_WMT_INVALID;
    if (RawFlagOut)
        *RawFlagOut = 0xFF;

    if (Hlen > 255 || (DataLen > 0 && !Data))
        return STATUS_INVALID_PARAMETER;

    HciHdr = (PMTK_HCI_CMD_HDR)CmdBuf;
    HciHdr->Opcode = BTMTK_HCI_OP_WMT;
    HciHdr->ParamLen = (UCHAR)Hlen;

    WmtHdr = (PMTK_WMT_HDR)(CmdBuf + sizeof(MTK_HCI_CMD_HDR));
    WmtHdr->Dir = 1;
    WmtHdr->Op = Op;
    WmtHdr->Dlen = DataLen + 1;
    WmtHdr->Flag = Flag;
    if (DataLen > 0)
        RtlCopyMemory(CmdBuf + sizeof(MTK_HCI_CMD_HDR) + sizeof(MTK_WMT_HDR), Data, DataLen);

    KeAcquireSpinLock(&FdoExt->WaitLock, &OldIrql);
    FdoExt->WaitMode = BtMtkWaitWmtEvent;
    FdoExt->WaitOpcode = Op;
    FdoExt->WaitCompleted = FALSE;
    FdoExt->WaitResponseLen = 0;
    KeClearEvent(&FdoExt->WaitEvent);
    KeReleaseSpinLock(&FdoExt->WaitLock, OldIrql);

    Status = BtMtkEnqueueTxPacket(FdoExt, BTMTK_PKT_COMMAND,
                                  CmdBuf, sizeof(MTK_HCI_CMD_HDR) + Hlen, TRUE);
    if (!NT_SUCCESS(Status))
    {
        KeAcquireSpinLock(&FdoExt->WaitLock, &OldIrql);
        FdoExt->WaitMode = BtMtkWaitNone;
        KeReleaseSpinLock(&FdoExt->WaitLock, OldIrql);
        return Status;
    }

    Timeout.QuadPart = -10000LL * TimeoutMs;
    Status = KeWaitForSingleObject(&FdoExt->WaitEvent, Executive, KernelMode, FALSE, &Timeout);

    KeAcquireSpinLock(&FdoExt->WaitLock, &OldIrql);
    FdoExt->WaitMode = BtMtkWaitNone;
    if (Status == STATUS_SUCCESS && FdoExt->WaitCompleted)
    {
        RespLen = FdoExt->WaitResponseLen;
        RtlCopyMemory(RespBuf, FdoExt->WaitResponse, RespLen);
    }
    KeReleaseSpinLock(&FdoExt->WaitLock, OldIrql);

    if (Status != STATUS_SUCCESS)
    {
        DPRINT1("btmtksdio: WMT op 0x%02x flag 0x%02x timed out (wait=0x%08lx)\n",
                Op, Flag, Status);
        return STATUS_IO_TIMEOUT;
    }

    if (RespLen < sizeof(MTK_HCI_WMT_EVT))
    {
        DPRINT1("btmtksdio: WMT op 0x%02x flag 0x%02x event too short (%lu bytes)\n",
                Op, Flag, RespLen);
        return STATUS_DATA_ERROR;
    }

    /* BtMtkTryCompleteInternalWait has already matched the WMT op */
    WmtEvt = (PMTK_HCI_WMT_EVT)RespBuf;

    if (RawFlagOut)
        *RawFlagOut = WmtEvt->WmtHdr.Flag;

    switch (Op)
    {
        case BTMTK_WMT_SEMAPHORE:
            /*
             * MT7668 ROM patch semaphore wire flags (shared with Wi-Fi F1):
             *   0 = PATCH_STATUS_NO_SEMA_NEED_PATCH (held by Wi-Fi F1 -> busy)
             *   1 = PATCH_STATUS_NO_NEED_TO_PATCH   (patch already downloaded)
             *   2 = PATCH_STATUS_GET_SEMA_NEED_PATCH (acquired -> download)
             *   3 = PATCH_STATUS_RELEASE_SEMA       (release response only)
             */
            switch (WmtEvt->WmtHdr.Flag)
            {
                case 0:
                    WmtStatus = BTMTK_WMT_PATCH_PROGRESS;
                    break;
                case 1:
                    WmtStatus = BTMTK_WMT_PATCH_DONE;
                    break;
                case 2:
                    WmtStatus = BTMTK_WMT_PATCH_UNDONE;
                    break;
                default:
                    WmtStatus = BTMTK_WMT_INVALID;
                    break;
            }
            break;

        case BTMTK_WMT_FUNC_CTRL:
            if (RespLen < sizeof(MTK_HCI_WMT_EVT) + 2)
            {
                WmtStatus = (WmtEvt->WmtHdr.Flag != 0)
                            ? BTMTK_WMT_ON_UNDONE
                            : BTMTK_WMT_ON_DONE;
            }
            else
            {
                USHORT BeStatus = ((USHORT)RespBuf[sizeof(MTK_HCI_WMT_EVT)] << 8) |
                                  RespBuf[sizeof(MTK_HCI_WMT_EVT) + 1];

                if (BeStatus == 0x0404)
                    WmtStatus = BTMTK_WMT_ON_DONE;
                else if (BeStatus == 0x0420)
                    WmtStatus = BTMTK_WMT_ON_PROGRESS;
                else
                    WmtStatus = BTMTK_WMT_ON_UNDONE;
            }
            break;

        case BTMTK_WMT_PATCH_DWNLD:
            if (WmtEvt->WmtHdr.Flag == 2)
                WmtStatus = BTMTK_WMT_PATCH_DONE;
            else if (WmtEvt->WmtHdr.Flag == 1)
                WmtStatus = BTMTK_WMT_PATCH_PROGRESS;
            else
                WmtStatus = BTMTK_WMT_PATCH_UNDONE;
            break;

        default:
            WmtStatus = BTMTK_WMT_ON_DONE;
            break;
    }

    if (WmtStatusOut)
        *WmtStatusOut = WmtStatus;
    return STATUS_SUCCESS;
}

static
NTSTATUS
BtMtkSendHciCmdSync(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ USHORT Opcode,
    _In_reads_bytes_opt_(ParamLen) const VOID *Params,
    _In_ UCHAR ParamLen,
    _Out_opt_ PUCHAR HciStatusOut,
    _In_ ULONG TimeoutMs)
{
    UCHAR CmdBuf[sizeof(MTK_HCI_CMD_HDR) + 255];
    PMTK_HCI_CMD_HDR HciHdr = (PMTK_HCI_CMD_HDR)CmdBuf;
    LARGE_INTEGER Timeout;
    KIRQL OldIrql;
    UCHAR RespBuf[260];
    ULONG RespLen = 0;
    NTSTATUS Status;

    if (HciStatusOut)
        *HciStatusOut = 0xFF;

    HciHdr->Opcode = Opcode;
    HciHdr->ParamLen = ParamLen;
    if (ParamLen > 0 && Params)
        RtlCopyMemory(CmdBuf + sizeof(MTK_HCI_CMD_HDR), Params, ParamLen);

    KeAcquireSpinLock(&FdoExt->WaitLock, &OldIrql);
    FdoExt->WaitMode = BtMtkWaitCmdComplete;
    FdoExt->WaitOpcode = Opcode;
    FdoExt->WaitCompleted = FALSE;
    FdoExt->WaitResponseLen = 0;
    KeClearEvent(&FdoExt->WaitEvent);
    KeReleaseSpinLock(&FdoExt->WaitLock, OldIrql);

    Status = BtMtkEnqueueTxPacket(FdoExt, BTMTK_PKT_COMMAND,
                                  CmdBuf, sizeof(MTK_HCI_CMD_HDR) + ParamLen, TRUE);
    if (!NT_SUCCESS(Status))
    {
        KeAcquireSpinLock(&FdoExt->WaitLock, &OldIrql);
        FdoExt->WaitMode = BtMtkWaitNone;
        KeReleaseSpinLock(&FdoExt->WaitLock, OldIrql);
        return Status;
    }

    Timeout.QuadPart = -10000LL * TimeoutMs;
    Status = KeWaitForSingleObject(&FdoExt->WaitEvent, Executive, KernelMode, FALSE, &Timeout);

    KeAcquireSpinLock(&FdoExt->WaitLock, &OldIrql);
    FdoExt->WaitMode = BtMtkWaitNone;
    if (Status == STATUS_SUCCESS && FdoExt->WaitCompleted)
    {
        RespLen = FdoExt->WaitResponseLen;
        RtlCopyMemory(RespBuf, FdoExt->WaitResponse, RespLen);
    }
    KeReleaseSpinLock(&FdoExt->WaitLock, OldIrql);

    if (Status != STATUS_SUCCESS)
    {
        DPRINT1("btmtksdio: HCI cmd 0x%04x timed out\n", Opcode);
        return STATUS_IO_TIMEOUT;
    }

    if (RespLen >= 6 && HciStatusOut)
        *HciStatusOut = RespBuf[5];
    return STATUS_SUCCESS;
}

static
NTSTATUS
BtMtkReadFirmwareFile(
    _In_z_ PCWSTR FileName,
    _Outptr_result_bytebuffer_(*Length) PUCHAR *Data,
    _Out_ PULONG Length)
{
    UNICODE_STRING Path;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    FILE_STANDARD_INFORMATION FileInfo;
    HANDLE Handle = NULL;
    PUCHAR Buffer;
    ULONG Size;
    NTSTATUS Status;

    *Data = NULL;
    *Length = 0;

    RtlInitUnicodeString(&Path, FileName);
    InitializeObjectAttributes(&Attributes, &Path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    Status = ZwCreateFile(&Handle,
                          GENERIC_READ | SYNCHRONIZE,
                          &Attributes,
                          &IoStatus,
                          NULL,
                          FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ,
                          FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL,
                          0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ZwQueryInformationFile(Handle, &IoStatus, &FileInfo,
                                    sizeof(FileInfo), FileStandardInformation);
    if (!NT_SUCCESS(Status) ||
        FileInfo.EndOfFile.QuadPart <= BTMTK_PATCH_HEADER_SIZE ||
        FileInfo.EndOfFile.QuadPart > BTMTK_FIRMWARE_MAX_SIZE)
    {
        ZwClose(Handle);
        return NT_SUCCESS(Status) ? STATUS_INVALID_IMAGE_FORMAT : Status;
    }

    Size = (ULONG)FileInfo.EndOfFile.QuadPart;
    Buffer = ExAllocatePoolWithTag(PagedPool, Size, BTMTK_TAG);
    if (!Buffer)
    {
        ZwClose(Handle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = ZwReadFile(Handle, NULL, NULL, NULL, &IoStatus, Buffer, Size, NULL, NULL);
    ZwClose(Handle);

    if (!NT_SUCCESS(Status) || IoStatus.Information < Size)
    {
        ExFreePoolWithTag(Buffer, BTMTK_TAG);
        return NT_SUCCESS(Status) ? STATUS_END_OF_FILE : Status;
    }

    *Data = Buffer;
    *Length = Size;
    return STATUS_SUCCESS;
}

static
NTSTATUS
BtMtkDownloadPatch(
    _In_ PBTMTK_FDO_EXT FdoExt)
{
    PUCHAR FwData = NULL;
    ULONG FwSize = 0;
    const UCHAR *Ptr;
    ULONG PayloadSize;
    ULONG Remaining;
    ULONG WmtStatus = BTMTK_WMT_INVALID;
    UCHAR FuncFlag = 0xFF;
    UCHAR Param = 1;
    NTSTATUS Status;

    Status = BtMtkReadFirmwareFile(BTMTK_FW_PRIMARY_PATH, &FwData, &FwSize);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("btmtksdio: %ws unavailable (0x%08lx), trying fallback %ws\n",
                BTMTK_FW_PRIMARY_PATH, Status, BTMTK_FW_FALLBACK_PATH);
        Status = BtMtkReadFirmwareFile(BTMTK_FW_FALLBACK_PATH, &FwData, &FwSize);
        if (!NT_SUCCESS(Status))
        {
            BtmtkLog("failed to load MT7668 BT firmware (0x%08lx)", Status);
            return Status;
        }
    }

    /* Power on data RAM before uploading ROM patch */
    Status = BtMtkSendWmtSync(FdoExt, BTMTK_WMT_FUNC_CTRL, 3, &Param, sizeof(Param),
                              &WmtStatus, &FuncFlag, 3000);
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("WMT_FUNC_CTRL(flag=3) data RAM power-on failed 0x%08lx (wmt=%lu, rx_flag=0x%02x)",
                 Status, WmtStatus, FuncFlag);
        ExFreePoolWithTag(FwData, BTMTK_TAG);
        return Status;
    }

    /* Skip 30-byte MT7668 ROM patch header */
    Ptr = FwData + BTMTK_PATCH_HEADER_SIZE;
    PayloadSize = FwSize - BTMTK_PATCH_HEADER_SIZE;
    Remaining = PayloadSize;

    while (Remaining > 0)
    {
        ULONG Chunk = min(Remaining, (ULONG)BTMTK_PATCH_CHUNK_SIZE);
        UCHAR Flag;

        if (Remaining <= Chunk)
            Flag = 3;
        else if (Remaining == PayloadSize)
            Flag = 1;
        else
            Flag = 2;

        Status = BtMtkSendWmtSync(FdoExt, BTMTK_WMT_PATCH_DWNLD, Flag,
                                  Ptr, (USHORT)Chunk, NULL, NULL, 3000);
        if (!NT_SUCCESS(Status))
        {
            BtmtkLog("WMT patch chunk failed at %lu/%lu (0x%08lx)",
                     PayloadSize - Remaining, PayloadSize, Status);
            ExFreePoolWithTag(FwData, BTMTK_TAG);
            return Status;
        }

        Ptr += Chunk;
        Remaining -= Chunk;
    }

    ExFreePoolWithTag(FwData, BTMTK_TAG);

    /* Activate downloaded ROM patch */
    Status = BtMtkSendWmtSync(FdoExt, BTMTK_WMT_RST, 4, NULL, 0, NULL, NULL, 3000);
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("WMT patch reset failed 0x%08lx", Status);
        return Status;
    }

    BtMtkSleepMs(12);
    BtmtkLog("ROM patch downloaded (%lu bytes)", PayloadSize);
    return STATUS_SUCCESS;
}

static
NTSTATUS
BtMtkSetupRadio(
    _In_ PBTMTK_FDO_EXT FdoExt)
{
    ULONG WmtStatus = BTMTK_WMT_INVALID;
    UCHAR SemFlag = 0xFF;
    UCHAR FuncFlag = 0xFF;
    UCHAR Param;
    ULONG Attempt;
    ULONG SemRetries = 0;
    MTK_TCI_SLEEP_CMD TciSleep;
    UCHAR HciStatus = 0;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    /*
     * 1. Query patch semaphore (Wi-Fi F1 may be downloading or may have
     * already loaded the shared MT7668 ROM patch). Retry up to 25 times
     * (100 ms each) while semaphore is busy (PATCH_PROGRESS) or while the
     * shared MCU transiently times out/errors during F1 initialization.
     */
    for (Attempt = 0; Attempt <= 25; Attempt++)
    {
        SemRetries = Attempt;
        SemFlag = 0xFF;
        WmtStatus = BTMTK_WMT_INVALID;
        Status = BtMtkSendWmtSync(FdoExt, BTMTK_WMT_SEMAPHORE, 1, NULL, 0,
                                  &WmtStatus, &SemFlag, 1000);
        if (NT_SUCCESS(Status) &&
            (WmtStatus == BTMTK_WMT_PATCH_DONE || WmtStatus == BTMTK_WMT_PATCH_UNDONE))
        {
            break;
        }

        if (FdoExt->Removing || FdoExt->SurpriseRemoved || Status == STATUS_DEVICE_REMOVED)
            break;

        if (Attempt < 25)
            BtMtkSleepMs(100);
    }

    BtmtkLog("WMT sem=0x%02x (status=%lu, retries=%lu)", SemFlag, WmtStatus, SemRetries);

    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("WMT sem failed 0x%08lx (flag=0x%02x, retries=%lu)",
                 Status, SemFlag, SemRetries);
        return Status;
    }

    if (WmtStatus == BTMTK_WMT_PATCH_PROGRESS)
    {
        BtmtkLog("WMT sem busy after %lu retries (flag=0x%02x)", SemRetries, SemFlag);
        return STATUS_DEVICE_BUSY;
    }

    if (WmtStatus != BTMTK_WMT_PATCH_DONE && WmtStatus != BTMTK_WMT_PATCH_UNDONE)
    {
        BtmtkLog("WMT sem unexpected flag=0x%02x (status=%lu)", SemFlag, WmtStatus);
        return STATUS_IO_DEVICE_ERROR;
    }

    if (WmtStatus == BTMTK_WMT_PATCH_UNDONE)
    {
        Status = BtMtkDownloadPatch(FdoExt);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    /* 2. Poll BT function state while any prior power transition is in progress */
    Param = 0;
    for (Attempt = 0; Attempt < 2500; Attempt++)
    {
        FuncFlag = 0xFF;
        WmtStatus = BTMTK_WMT_INVALID;
        Status = BtMtkSendWmtSync(FdoExt, BTMTK_WMT_FUNC_CTRL, 4,
                                  &Param, sizeof(Param), &WmtStatus, &FuncFlag, 3000);
        if (!NT_SUCCESS(Status))
        {
            BtmtkLog("WMT_FUNC_CTRL(flag=4) query failed 0x%08lx (wmt=%lu, rx_flag=0x%02x, attempt=%lu)",
                     Status, WmtStatus, FuncFlag, Attempt);
            return Status;
        }
        if (WmtStatus != BTMTK_WMT_ON_PROGRESS)
            break;
        BtMtkSleepMs(2);
    }
    if (WmtStatus == BTMTK_WMT_ON_PROGRESS)
    {
        BtmtkLog("WMT_FUNC_CTRL(flag=4) timed out in ON_PROGRESS (wmt=%lu, rx_flag=0x%02x)",
                 WmtStatus, FuncFlag);
        return STATUS_IO_TIMEOUT;
    }

    /* 3. Power on BT subsystem via WMT_FUNC_CTRL (matching Linux mt76xx_setup) */
    if (WmtStatus != BTMTK_WMT_ON_DONE)
    {
        Param = 1;
        FuncFlag = 0xFF;
        WmtStatus = BTMTK_WMT_INVALID;
        Status = BtMtkSendWmtSync(FdoExt, BTMTK_WMT_FUNC_CTRL, 0,
                                  &Param, sizeof(Param), &WmtStatus, &FuncFlag, 5000);
        if (!NT_SUCCESS(Status))
        {
            BtmtkLog("WMT_FUNC_CTRL(flag=0) BT power-on failed 0x%08lx (wmt=%lu, rx_flag=0x%02x)",
                     Status, WmtStatus, FuncFlag);
            return Status;
        }
        if (WmtStatus != BTMTK_WMT_ON_DONE)
        {
            BtmtkLog("WMT_FUNC_CTRL(flag=0) BT power-on status=%lu rx_flag=0x%02x",
                     WmtStatus, FuncFlag);
        }
    }

    /* 4. Configure MT7668 TCI sleep parameters (HCI vendor opcode 0xFC7A) */
    TciSleep.Mode = 0x00;
    TciSleep.Duration = 0x0640;
    TciSleep.HostDuration = 0x0640;
    TciSleep.HostWakeupPin = 0x00;
    TciSleep.TimeCompensation = 0x00;

    Status = BtMtkSendHciCmdSync(FdoExt, BTMTK_HCI_OP_TCI_SLEEP,
                                 &TciSleep, sizeof(TciSleep), &HciStatus, 3000);
    if (!NT_SUCCESS(Status) || HciStatus != 0)
    {
        DPRINT1("btmtksdio: HCI 0xFC7A TCI sleep warning (status=0x%08lx hci=0x%02x)\n",
                Status, HciStatus);
    }

    BtMtkOpenRxChannels(FdoExt);
    FdoExt->RadioReady = TRUE;
    BtmtkLog("BT powered on, PDO MS_BTHX_BTHMINI ready");
    return STATUS_SUCCESS;
}

static
NTSTATUS
BtMtkAllocateBuffers(
    _Inout_ PBTMTK_FDO_EXT FdoExt)
{
    FdoExt->RegBuffer = ExAllocatePoolWithTag(NonPagedPool, 64, BTMTK_TAG);
    FdoExt->TxBuffer = ExAllocatePoolWithTag(NonPagedPool, BTMTK_TX_BUFFER_SIZE, BTMTK_TAG);
    FdoExt->RxBuffer = ExAllocatePoolWithTag(NonPagedPool, BTMTK_RX_BUFFER_SIZE, BTMTK_TAG);
    if (!FdoExt->RegBuffer || !FdoExt->TxBuffer || !FdoExt->RxBuffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    FdoExt->RegMdl = IoAllocateMdl(FdoExt->RegBuffer, 64, FALSE, FALSE, NULL);
    if (!FdoExt->RegMdl)
        return STATUS_INSUFFICIENT_RESOURCES;

    MmBuildMdlForNonPagedPool(FdoExt->RegMdl);
    return STATUS_SUCCESS;
}

static
VOID
BtMtkFreeBuffers(
    _Inout_ PBTMTK_FDO_EXT FdoExt)
{
    if (FdoExt->RegMdl)
    {
        IoFreeMdl(FdoExt->RegMdl);
        FdoExt->RegMdl = NULL;
    }
    if (FdoExt->RegBuffer)
    {
        ExFreePoolWithTag(FdoExt->RegBuffer, BTMTK_TAG);
        FdoExt->RegBuffer = NULL;
    }
    if (FdoExt->TxBuffer)
    {
        ExFreePoolWithTag(FdoExt->TxBuffer, BTMTK_TAG);
        FdoExt->TxBuffer = NULL;
    }
    if (FdoExt->RxBuffer)
    {
        ExFreePoolWithTag(FdoExt->RxBuffer, BTMTK_TAG);
        FdoExt->RxBuffer = NULL;
    }
}

static
NTSTATUS
BtMtkAcquireDriverOwn(
    _In_ PBTMTK_FDO_EXT FdoExt)
{
    ULONG Attempt;
    ULONG Val = 0;
    NTSTATUS Status;

    Status = BtMtkWriteReg32(FdoExt, MTK_REG_CHLPCR, MTK_C_FW_OWN_REQ_CLR);
    if (!NT_SUCCESS(Status))
        return Status;

    for (Attempt = 0; Attempt < 500; Attempt++)
    {
        Status = BtMtkReadReg32(FdoExt, MTK_REG_CHLPCR, &Val);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Val & MTK_C_COM_DRV_OWN)
        {
            FdoExt->DriverOwnAcquired = TRUE;
            return STATUS_SUCCESS;
        }
        BtMtkSleepMs(2);
    }

    DPRINT1("btmtksdio: timeout waiting for driver ownership (CHLPCR=0x%08lx)\n", Val);
    return STATUS_IO_TIMEOUT;
}

static
VOID
BtMtkReleaseDriverOwn(
    _In_ PBTMTK_FDO_EXT FdoExt)
{
    ULONG Attempt;
    ULONG Val = 0;

    if (!FdoExt->DriverOwnAcquired || FdoExt->SurpriseRemoved)
        return;

    if (NT_SUCCESS(BtMtkWriteReg32(FdoExt, MTK_REG_CHLPCR, MTK_C_FW_OWN_REQ_SET)))
    {
        for (Attempt = 0; Attempt < 100; Attempt++)
        {
            if (!NT_SUCCESS(BtMtkReadReg32(FdoExt, MTK_REG_CHLPCR, &Val)))
                break;
            if (!(Val & MTK_C_COM_DRV_OWN))
                break;
            BtMtkSleepMs(2);
        }
    }
    FdoExt->DriverOwnAcquired = FALSE;
}

NTSTATUS
BtMtkHwStart(
    _In_ PBTMTK_FDO_EXT FdoExt)
{
    SDBUS_INTERFACE_PARAMETERS Params;
    UCHAR FnNum = 0;
    USHORT BlockLen = BTMTK_SDIO_BLOCK_SIZE;
    BOOLEAN IntEnable = TRUE;
    ULONG RegVal = 0;
    HANDLE ThreadHandle = NULL;
    NTSTATUS Status;

    if (FdoExt->HwStarted)
        return STATUS_SUCCESS;

    FdoExt->StopWorker = FALSE;
    FdoExt->RadioReady = FALSE;
    FdoExt->HwTxReady = FALSE;
    FdoExt->IrqPending = 0;
    FdoExt->IoErrors = 0;
    FdoExt->ByteModeOnly = FALSE;
    FdoExt->BlockModeFailures = 0;

    Status = BtMtkAllocateBuffers(FdoExt);
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("buffer alloc failed 0x%08lx", Status);
        goto Fail;
    }

    RtlZeroMemory(&FdoExt->SdBus, sizeof(FdoExt->SdBus));
    Status = SdBusOpenInterface(FdoExt->PhysicalDeviceObject,
                                &FdoExt->SdBus,
                                sizeof(SDBUS_INTERFACE_STANDARD),
                                SDBUS_INTERFACE_VERSION);
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("SdBusOpenInterface failed 0x%08lx", Status);
        goto Fail;
    }
    FdoExt->SdBusOpen = TRUE;

    /* Initialize SDIO interface without IRQ first so sdbus enables Function 2 */
    RtlZeroMemory(&Params, sizeof(Params));
    Params.Size = sizeof(Params);
    Params.TargetObject = FdoExt->LowerDevice;
    Params.DeviceGeneratesInterrupts = FALSE;
    Status = FdoExt->SdBus.InitializeInterface(FdoExt->SdBus.Context, &Params);
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("InitializeInterface(init) failed 0x%08lx", Status);
        goto Fail;
    }

    if (NT_SUCCESS(BtMtkSdioProperty(FdoExt, FALSE, SDP_FUNCTION_NUMBER, &FnNum, sizeof(FnNum))) &&
        FnNum != 0)
    {
        FdoExt->FunctionNumber = FnNum;
    }
    else
    {
        FdoExt->FunctionNumber = BTMTK_DEFAULT_FUNCTION;
    }

    /* Configure SDIO Function 2 block size (256 bytes) */
    Status = BtMtkSdioProperty(FdoExt, TRUE, SDP_FUNCTION_BLOCK_LENGTH,
                               &BlockLen, sizeof(BlockLen));
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("F%u set block size 256 failed 0x%08lx",
                 FdoExt->FunctionNumber, Status);
        goto Fail;
    }

    /* Acquire MT7668 BT driver ownership */
    Status = BtMtkAcquireDriverOwn(FdoExt);
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("F%u drv_own failed 0x%08lx", FdoExt->FunctionNumber, Status);
        goto Fail;
    }

    BtmtkLog("F%u enabled, drv_own OK", FdoExt->FunctionNumber);

    /* Mask chip interrupts and clear any pending status before registering IRQ callback */
    BtMtkWriteReg32(FdoExt, MTK_REG_CHLPCR, MTK_C_INT_EN_CLR);
    BtMtkWriteReg32(FdoExt, MTK_REG_CHIER, 0);
    if (NT_SUCCESS(BtMtkReadReg32(FdoExt, MTK_REG_CHISR, &RegVal)) && (RegVal & MTK_INT_MASK))
        BtMtkWriteReg32(FdoExt, MTK_REG_CHISR, RegVal);

    /* Register SDIO card interrupt callback (sdbus enables CCCR_IEN for our function) */
    RtlZeroMemory(&Params, sizeof(Params));
    Params.Size = sizeof(Params);
    Params.TargetObject = FdoExt->LowerDevice;
    Params.DeviceGeneratesInterrupts = TRUE;
    Params.CallbackAtDpcLevel = TRUE;
    Params.CallbackRoutine = BtMtkSdioCardInterrupt;
    Params.CallbackRoutineContext = FdoExt;
    Status = FdoExt->SdBus.InitializeInterface(FdoExt->SdBus.Context, &Params);
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("InitializeInterface(IRQ) failed 0x%08lx", Status);
        goto Fail;
    }
    FdoExt->InterruptRegistered = TRUE;

    Status = BtMtkSdioProperty(FdoExt, TRUE, SDP_FUNCTION_INT_ENABLE,
                               &IntEnable, sizeof(IntEnable));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("btmtksdio: SDP_FUNCTION_INT_ENABLE failed 0x%08lx\n", Status);
    }

    /* Configure chip SDIO interrupt control (W1C CHISR) and enable RX/TX interrupts */
    if (NT_SUCCESS(BtMtkReadReg32(FdoExt, MTK_REG_CSDIOCSR, &RegVal)))
        BtMtkWriteReg32(FdoExt, MTK_REG_CSDIOCSR, RegVal | MTK_SDIO_INT_CTL);

    if (NT_SUCCESS(BtMtkReadReg32(FdoExt, MTK_REG_CHCR, &RegVal)))
        BtMtkWriteReg32(FdoExt, MTK_REG_CHCR, RegVal | MTK_C_INT_CLR_CTRL);

    Status = BtMtkWriteReg32(FdoExt, MTK_REG_CHIER,
                             MTK_RX_DONE_INT | MTK_TX_EMPTY | MTK_TX_FIFO_OVERFLOW);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Status = BtMtkWriteReg32(FdoExt, MTK_REG_CHLPCR, MTK_C_INT_EN_SET);
    if (!NT_SUCCESS(Status))
        goto Fail;

    FdoExt->HwTxReady = TRUE;

    /* Start dedicated I/O worker thread */
    Status = PsCreateSystemThread(&ThreadHandle,
                                  THREAD_ALL_ACCESS,
                                  NULL,
                                  NULL,
                                  NULL,
                                  BtMtkWorkerThread,
                                  FdoExt);
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("PsCreateSystemThread failed 0x%08lx", Status);
        goto Fail;
    }

    Status = ObReferenceObjectByHandle(ThreadHandle,
                                       SYNCHRONIZE,
                                       *PsThreadType,
                                       KernelMode,
                                       (PVOID *)&FdoExt->WorkerThread,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        /* BtMtkHwStop frees the I/O buffers, so the worker must be gone first */
        FdoExt->WorkerThread = NULL;
        FdoExt->StopWorker = TRUE;
        KeSetEvent(&FdoExt->WorkerEvent, IO_NO_INCREMENT, FALSE);
        ZwWaitForSingleObject(ThreadHandle, FALSE, NULL);
        ZwClose(ThreadHandle);
        goto Fail;
    }
    ZwClose(ThreadHandle);

    FdoExt->HwStarted = TRUE;

    /* Run WMT firmware check/download, BT power-on, and 0xFC7A setup */
    ExSetTimerResolution(BTMTK_SETUP_TIMER_RESOLUTION, TRUE);
    Status = BtMtkSetupRadio(FdoExt);
    ExSetTimerResolution(0, FALSE);
    if (!NT_SUCCESS(Status))
        goto Fail;

    return STATUS_SUCCESS;

Fail:
    BtMtkHwStop(FdoExt, FALSE);
    return Status;
}

VOID
BtMtkHwStop(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ BOOLEAN PowerDownChip)
{
    SDBUS_INTERFACE_PARAMETERS Params;
    BOOLEAN IntEnable = FALSE;

    FdoExt->RadioReady = FALSE;

    /* Gracefully power down BT subsystem while worker is still running */
    if (PowerDownChip && FdoExt->HwStarted && FdoExt->WorkerThread && !FdoExt->SurpriseRemoved)
    {
        UCHAR Param = 0;

        BtMtkSendWmtSync(FdoExt, BTMTK_WMT_FUNC_CTRL, 0, &Param, sizeof(Param), NULL, NULL, 1000);
    }

    /* Stop worker thread cleanly */
    FdoExt->StopWorker = TRUE;
    KeSetEvent(&FdoExt->WorkerEvent, IO_NO_INCREMENT, FALSE);
    if (FdoExt->WorkerThread)
    {
        KeWaitForSingleObject(FdoExt->WorkerThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(FdoExt->WorkerThread);
        FdoExt->WorkerThread = NULL;
    }

    BtMtkFlushTxQueue(FdoExt);

    /* Mask chip interrupts and unregister SDIO IRQ callback */
    if (FdoExt->SdBusOpen)
    {
        if (!FdoExt->SurpriseRemoved && FdoExt->DriverOwnAcquired)
        {
            BtMtkWriteReg32(FdoExt, MTK_REG_CHLPCR, MTK_C_INT_EN_CLR);
            BtMtkWriteReg32(FdoExt, MTK_REG_CHIER, 0);
        }

        if (FdoExt->InterruptRegistered)
        {
            if (!FdoExt->SurpriseRemoved)
                BtMtkSdioProperty(FdoExt, TRUE, SDP_FUNCTION_INT_ENABLE, &IntEnable, sizeof(IntEnable));

            RtlZeroMemory(&Params, sizeof(Params));
            Params.Size = sizeof(Params);
            Params.TargetObject = FdoExt->LowerDevice;
            Params.DeviceGeneratesInterrupts = FALSE;
            FdoExt->SdBus.InitializeInterface(FdoExt->SdBus.Context, &Params);
            FdoExt->InterruptRegistered = FALSE;
        }

        BtMtkReleaseDriverOwn(FdoExt);

        if (FdoExt->SdBus.InterfaceDereference)
            FdoExt->SdBus.InterfaceDereference(FdoExt->SdBus.Context);
        RtlZeroMemory(&FdoExt->SdBus, sizeof(FdoExt->SdBus));
        FdoExt->SdBusOpen = FALSE;
    }

    FdoExt->HwStarted = FALSE;
    BtMtkFreeBuffers(FdoExt);
}
