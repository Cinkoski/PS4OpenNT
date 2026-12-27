/*
 * PROJECT:     LiberNT Sony PS4 Baikal Gigabit Ethernet Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hardware register definitions and adapter state for Baikal GbE (104D:90D8)
 * COPYRIGHT:   Copyright 2026 LiberNT Contributors
 */

#pragma once

#include <ntddk.h>
#include <ndis.h>
#include <ifdef.h>
#include <ipifcons.h>

#define NDEBUG
#include <libernt/debug.h>

#ifndef ETH_LENGTH_OF_ADDRESS
#define ETH_LENGTH_OF_ADDRESS 6
#endif

#define PS4GBE_TAG 'ebG4'

/* PCI identity */
#define PS4GBE_VENDOR_ID        0x104D
#define PS4GBE_DEVICE_ID        0x90D8
#define PS4GBE_GLUE_DEV         0x14
#define PS4GBE_GLUE_FN          4
#define PS4GBE_GLUE_ID          0x90DB104DUL
#define PS4GBE_GLUE_GATE_OFFSET 0x110450ULL

/* BAR0 MMIO register offsets */
#define PS4GBE_REG_MDIO         0x00
#define PS4GBE_REG_MAC_STATUS   0x04
#define PS4GBE_REG_MAC_CFG      0x08
#define PS4GBE_REG_ARL_CFG      0x10
#define PS4GBE_REG_MAC_HIGH     0x14
#define PS4GBE_REG_MAC_LOW      0x18
#define PS4GBE_REG_TX_DMA_CTRL  0x34
#define PS4GBE_REG_RX_DMA_CTRL  0x38
#define PS4GBE_REG_TX_DPTR      0x3C
#define PS4GBE_REG_RX_DPTR      0x40
#define PS4GBE_REG_TX_BASE      0x44
#define PS4GBE_REG_RX_BASE      0x48
#define PS4GBE_REG_INT_STATUS   0x50
#define PS4GBE_REG_INT_MASK     0x54
#define PS4GBE_MMIO_MIN_LENGTH  0x58

/* MDIO register bits and MT7531 PHY commands */
#define PS4GBE_MDIO_DONE        0x00008000UL
#define PS4GBE_MDIO_BUSY        0x00006000UL
#define PS4GBE_MDIO_C22_READ    0x00004000UL
#define PS4GBE_MDIO_DATA_SHIFT  16

#define PS4GBE_PHY_MMD30_ADDR_0147  0x01471E20UL
#define PS4GBE_PHY_MMD30_DATA_READ  0x00001EE0UL
#define PS4GBE_PHY_MMD30_DATA_WR0   0x00001E60UL
#define PS4GBE_PHY_MMD30_LOCK_BIT   0x0010U

/* Standard IEEE 802.3 Clause 22 PHY registers */
#define PS4GBE_MII_BMCR         0
#define PS4GBE_MII_BMSR         1
#define PS4GBE_MII_PHYSID1      2
#define PS4GBE_MII_PHYSID2      3
#define PS4GBE_MII_ANAR         4
#define PS4GBE_MII_LPA          5
#define PS4GBE_MII_CTRL1000     9
#define PS4GBE_MII_STAT1000     10

#define PS4GBE_BMSR_LSTATUS     0x0004U
#define PS4GBE_ANAR_10H         0x0020U
#define PS4GBE_ANAR_10F         0x0040U
#define PS4GBE_ANAR_100H        0x0080U
#define PS4GBE_ANAR_100F        0x0100U
#define PS4GBE_CTRL1000_1000H   0x0100U
#define PS4GBE_CTRL1000_1000F   0x0200U
#define PS4GBE_STAT1000_1000H   0x0400U
#define PS4GBE_STAT1000_1000F   0x0800U

/* MAC / DMA / interrupt control values */
#define PS4GBE_MAC_STAT_LINK    0x00000001UL
#define PS4GBE_MAC_CFG_DEFAULT  0x0F597C00UL
#define PS4GBE_ARL_CFG_DEFAULT  0x00000085UL
#define PS4GBE_DMA_ENABLE       0x00000001UL
#define PS4GBE_DMA_STOP         0x00000002UL
#define PS4GBE_DMA_RESUME       0x00000004UL
#define PS4GBE_INT_MASK_ALL     0x007FFFFAUL

/* Ring and frame geometry */
#define PS4GBE_RING_SIZE        256
#define PS4GBE_RING_MASK        (PS4GBE_RING_SIZE - 1)
#define PS4GBE_RING_ALIGN       0x4000UL
#define PS4GBE_BUF_SIZE         0x600UL
#define PS4GBE_BUFS_PER_PAGE    (PAGE_SIZE / PS4GBE_BUF_SIZE)
#define PS4GBE_BUF_PAGE_COUNT   (PS4GBE_RING_SIZE / PS4GBE_BUFS_PER_PAGE)
#define PS4GBE_DMA_LIMIT        0x7FFFFFFFULL

#define PS4GBE_ETH_HEADER_SIZE  14
#define PS4GBE_ETH_MIN_FRAME    60
#define PS4GBE_MTU              1500
#define PS4GBE_MAX_FRAME_SIZE   1514
#define PS4GBE_MAX_MULTICAST    32

/* Descriptor word 0 flags and TX sentinel */
#define PS4GBE_DESC_COWN        0x80000000UL
#define PS4GBE_DESC_EOR         0x40000000UL
#define PS4GBE_DESC_FS          0x20000000UL
#define PS4GBE_DESC_LS          0x10000000UL
#define PS4GBE_RX_OVERSIZE      0x02000000UL
#define PS4GBE_RX_CRC_ERR       0x01000000UL
#define PS4GBE_RX_VLAN_TAG      0x00100000UL
#define PS4GBE_RX_LEN_MASK      0x000007FFUL
#define PS4GBE_TX_SENTINEL      0xFFFF0000UL
#define PS4GBE_TX_DONE_MAX      0xFFFEFFFFUL

/* Polling intervals */
#define PS4GBE_POLL_PERIOD_MS       1
#define PS4GBE_CLOCK_RESOLUTION     10000   /* 1 ms in 100 ns units */
#define PS4GBE_POLL_IDLE_PERIOD_MS  200
#define PS4GBE_LINK_POLL_100NS      2500000ULL /* 250 ms */
#define PS4GBE_RX_BATCH             64
#define PS4GBE_RX_POLL_BATCHES      (PS4GBE_RING_SIZE / PS4GBE_RX_BATCH)
#define PS4GBE_TX_PENDING_MAX       1024 /* NBLs held while the TX ring is full */
#define PS4GBE_TX_STALL_TICKS       8   /* link polls without TX progress, ~2 s */

#define PS4GBE_DRIVER_VERSION   0x0100
#define PS4GBE_MAC_OPTIONS      (NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | \
                                 NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | \
                                 NDIS_MAC_OPTION_NO_LOOPBACK)
#define PS4GBE_SUPPORTED_FILTERS (NDIS_PACKET_TYPE_DIRECTED | \
                                  NDIS_PACKET_TYPE_MULTICAST | \
                                  NDIS_PACKET_TYPE_ALL_MULTICAST | \
                                  NDIS_PACKET_TYPE_BROADCAST | \
                                  NDIS_PACKET_TYPE_PROMISCUOUS)

typedef struct _PS4GBE_DESC
{
    ULONG Word0;
    ULONG Word1;
    ULONG Word2;
    ULONG Word3;
} PS4GBE_DESC, *PPS4GBE_DESC;

C_ASSERT(sizeof(PS4GBE_DESC) == 16);
C_ASSERT((PS4GBE_RING_SIZE % PS4GBE_BUFS_PER_PAGE) == 0);

#define PS4GBE_RING_BYTES       0x4000UL
#define PS4GBE_RING_ALLOC_BYTES (PS4GBE_RING_ALIGN + PS4GBE_RING_BYTES)

typedef struct _PS4GBE_BUFFER
{
    PUCHAR VirtualAddress;
    PHYSICAL_ADDRESS PhysicalAddress;
} PS4GBE_BUFFER, *PPS4GBE_BUFFER;

typedef struct _PS4GBE_RX_SLOT
{
    PS4GBE_BUFFER Buffer;
    PMDL Mdl;
    PNET_BUFFER_LIST NetBufferList;
} PS4GBE_RX_SLOT, *PPS4GBE_RX_SLOT;

typedef struct _PS4GBE_ADAPTER
{
    NDIS_HANDLE MiniportHandle;
    NDIS_HANDLE RxNblPool;
    NDIS_HANDLE PollTimer;
    NDIS_HANDLE LinkWorkItem;

    PUCHAR Regs;
    ULONG RegsLength;
    PHYSICAL_ADDRESS RegsPhysical;

    PVOID TxRingRaw;
    PPS4GBE_DESC TxRing;
    PHYSICAL_ADDRESS TxRingPhysical;

    PVOID RxRingRaw;
    PPS4GBE_DESC RxRing;
    PHYSICAL_ADDRESS RxRingPhysical;

    PVOID TxPages[PS4GBE_BUF_PAGE_COUNT];
    PVOID RxPages[PS4GBE_BUF_PAGE_COUNT];
    PS4GBE_BUFFER TxBuffers[PS4GBE_RING_SIZE];
    PS4GBE_RX_SLOT RxSlots[PS4GBE_RING_SIZE];

    ULONG TxHead;
    ULONG TxTail;
    ULONG TxInFlight;
    ULONG RxIndex;
    PNET_BUFFER_LIST TxPendingHead; /* TxLock: waiting for ring space, in order */
    PNET_BUFFER_LIST TxPendingTail;
    ULONG TxPendingCount;
    BOOLEAN TxWedged;           /* TxLock: recovery failed, do not wait for ring space */
    ULONG TxReclaimed;          /* Free-running count of completed descriptors */
    ULONG TxStallMark;          /* TxReclaimed at the last link poll */
    ULONG TxStallTicks;

    NDIS_SPIN_LOCK TxLock;
    NDIS_SPIN_LOCK RxLock;
    NDIS_SPIN_LOCK LinkWorkLock;
    FAST_MUTEX MdioMutex;

    volatile LONG PollActive;
    BOOLEAN LinkWorkPending;    /* LinkWorkLock */
    KEVENT LinkWorkIdleEvent;
    EX_RUNDOWN_REF DatapathRundown; /* Held across every NDIS datapath call; run down while paused */
    ULONG CurrentPollPeriodMs;
    BOOLEAN ClockRaised;        /* PASSIVE_LEVEL: initialize, link work, release */
    BOOLEAN Running;
    BOOLEAN Paused;
    BOOLEAN Halting;
    BOOLEAN BusMasterEnabled;
    ULONG64 LastLinkPoll;       /* Interrupt time; poll timer only */

    UCHAR PhyAddr;
    BOOLEAN PhyFound;

    UCHAR PermanentMacAddress[ETH_LENGTH_OF_ADDRESS];
    UCHAR CurrentMacAddress[ETH_LENGTH_OF_ADDRESS];
    UCHAR MulticastList[PS4GBE_MAX_MULTICAST * ETH_LENGTH_OF_ADDRESS];
    ULONG MulticastCount;
    ULONG PacketFilter;
    ULONG Lookahead;
    BOOLEAN FilterLogged;

    NDIS_MEDIA_CONNECT_STATE MediaConnectState;
    NDIS_MEDIA_DUPLEX_STATE MediaDuplexState;
    ULONG64 LinkSpeed;

    ULONG64 TxPackets;
    ULONG64 TxBytes;
    ULONG64 TxErrors;
    ULONG64 RxPackets;
    ULONG64 RxBytes;
    ULONG64 RxErrors;
    ULONG64 RxNoBuffer;
    ULONG64 RxUcastPackets;
    ULONG64 RxMcastPackets;
    ULONG64 RxBcastPackets;
    ULONG64 TxUcastPackets;
    ULONG64 TxMcastPackets;
    ULONG64 TxBcastPackets;

    ULONG TxLogCount;
    ULONG RxLogCount;
    ULONG ErrLogCount;
} PS4GBE_ADAPTER, *PPS4GBE_ADAPTER;
