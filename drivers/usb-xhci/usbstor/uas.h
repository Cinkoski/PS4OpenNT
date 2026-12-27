/*
 * PROJECT:     ReactOS Universal Serial Bus Bulk Storage Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     USB Attached SCSI wire format and transport state
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#ifndef _USBSTOR_UAS_H_
#define _USBSTOR_UAS_H_

/* Pipe usage descriptor and SuperSpeed endpoint companion descriptor */
#define USBSTOR_UAS_PIPE_USAGE_DESCRIPTOR   0x24
#define USBSTOR_UAS_COMPANION_DESCRIPTOR    0x30
#define USBSTOR_UAS_COMPANION_STREAMS       0x1F

/* Information units. All multi-byte fields are big endian. */
#define USBSTOR_UAS_IU_COMMAND              0x01
#define USBSTOR_UAS_IU_SENSE                0x03

#define USBSTOR_UAS_COMMAND_IU_LENGTH       32
#define USBSTOR_UAS_SENSE_IU_HEADER         16
#define USBSTOR_UAS_SENSE_IU_MINIMUM        8
#define USBSTOR_UAS_MAX_SENSE               252

/* Pipes, in the order of the pipe IDs 1 to 4 */
#define USBSTOR_UAS_PIPE_COMMAND            0
#define USBSTOR_UAS_PIPE_STATUS             1
#define USBSTOR_UAS_PIPE_DATA_IN            2
#define USBSTOR_UAS_PIPE_DATA_OUT           3
#define USBSTOR_UAS_PIPES                   4

#define USBSTOR_UAS_MAX_STREAMS             32

/* The status IU gets a buffer that the device cannot overrun. */
#define USBSTOR_UAS_STATUS_OFFSET           512
#define USBSTOR_UAS_STATUS_LENGTH           (USBSTOR_UAS_SENSE_IU_HEADER + USBSTOR_UAS_MAX_SENSE)
#define USBSTOR_UAS_BUFFER_SIZE             1024

/* Times in units of 100 ns */
#define USBSTOR_UAS_MILLISECOND             10000LL
#define USBSTOR_UAS_TICK                    (1000 * USBSTOR_UAS_MILLISECOND)
#define USBSTOR_UAS_BACKOFF                 (10 * USBSTOR_UAS_MILLISECOND)
#define USBSTOR_UAS_DATA_GRACE              (100 * USBSTOR_UAS_MILLISECOND)
#define USBSTOR_UAS_STRIKE_WINDOW           (600 * 1000 * USBSTOR_UAS_MILLISECOND)

/* This many recoveries within the window end the use of UAS until the next start */
#define USBSTOR_UAS_MAX_STRIKES             3

/* How often a request returns to the queue because the task set was full */
#define USBSTOR_UAS_MAX_REQUEUES            100

#define USBSTOR_UAS_PROBE_TIMEOUT           5

typedef struct
{
    UCHAR InterfaceNumber;
    UCHAR AlternateSetting;
    UCHAR Endpoint[USBSTOR_UAS_PIPES];
    ULONG StreamCount;                              // the smallest number that the stream pipes support
} USBSTOR_UAS_SETTING, *PUSBSTOR_UAS_SETTING;

typedef enum
{
    UasPhaseStatus,
    UasPhaseData,
    UasPhaseCommand,
    UasPhaseCount
} USBSTOR_UAS_PHASE_KIND;

typedef struct
{
    struct _USBSTOR_UAS_TAG *Tag;
    USBSTOR_UAS_PHASE_KIND Kind;
    PIRP Irp;
    BOOLEAN Pending;                                // the USB stack owns the IRP
    BOOLEAN Succeeded;
    struct _URB_BULK_OR_INTERRUPT_TRANSFER Urb;
} USBSTOR_UAS_PHASE, *PUSBSTOR_UAS_PHASE;

/*
 * One command. Everything it needs is allocated at start, so that paging I/O
 * never waits for memory of this driver.
 */
typedef struct _USBSTOR_UAS_TAG
{
    struct _USBSTOR_UAS *Uas;
    USHORT Id;                                      // tag and stream ID, starts at 1
    USBSTOR_UAS_PHASE Phase[UasPhaseCount];
    PUCHAR CommandIu;
    PUCHAR StatusIu;
    PMDL CommandMdl;
    PMDL StatusMdl;
    PMDL PartialMdl;                                // describes a part of the buffer of a request

    /* The rest is per command and protected by the lock of the transport */
    ULONG References;                               // zero while the tag is free
    PIRP Irp;
    PSCSI_REQUEST_BLOCK Srb;
    ULONG Sequence;
    ULONG Requeues;
    UCHAR Lun;
    BOOLEAN DataIn;
    BOOLEAN Barrier;
    BOOLEAN CommandSent;
    BOOLEAN StatusSeen;
    BOOLEAN DataCancelled;
    BOOLEAN Failed;                                 // starts no further phase
    BOOLEAN NoResources;
    BOOLEAN TimedOut;
    UCHAR ScsiStatus;
    USHORT SenseLength;
    ULONGLONG Deadline;                             // zero if the command may run forever
    ULONGLONG DataDeadline;                         // set by a good status that overtook the data
} USBSTOR_UAS_TAG, *PUSBSTOR_UAS_TAG;

typedef struct _USBSTOR_UAS
{
    PFDO_DEVICE_EXTENSION Fdo;
    PIO_WORKITEM RecoveryWorkItem;
    PUCHAR Buffers;
    ULONG TagCount;
    USBD_PIPE_HANDLE CommandPipe;
    USBD_STREAM_INFORMATION Streams[USBSTOR_UAS_PIPES][USBSTOR_UAS_MAX_STREAMS];

    KSPIN_LOCK Lock;
    LIST_ENTRY Queue;                               // requests without a tag, oldest first
    LIST_ENTRY FlushWaiters;
    ULONG LastSequence;
    ULONG RequestCount;                             // accepted requests
    ULONG References;                               // accepted requests and a running recovery
    KEVENT Idle;                                    // set while there are no references
    ULONG ActiveTags;
    ULONG TagLimit;
    KEVENT Drained;                                 // set when the last active tag became free
    BOOLEAN BarrierActive;
    BOOLEAN Pumping;
    BOOLEAN Backoff;                                // wait for the timer before the next command
    BOOLEAN Recovering;
    BOOLEAN ResetRequired;                          // the last recovery failed
    BOOLEAN Probing;
    BOOLEAN Gone;
    BOOLEAN Bot;                                    // the device went back to bulk-only transport
    ULONG Strikes;
    ULONGLONG LastStrike;

    BOOLEAN TimerArmed;
    ULONGLONG TimerDue;
    KTIMER Timer;
    KDPC TimerDpc;

    USBSTOR_UAS_TAG Tag[USBSTOR_UAS_MAX_STREAMS];
} USBSTOR_UAS, *PUSBSTOR_UAS;

typedef struct
{
    LIST_ENTRY ListEntry;
    KEVENT Event;
    ULONG Sequence;                                 // the last request to wait for
    ULONG Remaining;
} USBSTOR_UAS_FLUSH_WAITER, *PUSBSTOR_UAS_FLUSH_WAITER;

#endif // _USBSTOR_UAS_H_
