/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * usbboot.c - polled xHCI + USB Mass Storage BOT driver for direct boot.wim loading.
 *
 * Supports both PS4 Slim Baikal xHCI controllers (0:20.7 BAR0 & BAR4: CSZ=1
 * 64-byte contexts, AC64=0 31-bit < 2 GiB DMA, 1 scratchpad, PPC=1) and
 * generic/QEMU PCI xHCI controllers (CSZ=0 32-byte contexts, 0 scratchpads).
 * Handles USB 3.0 SuperSpeed (auto-enabled U0) and USB 2.0 High/Full-Speed
 * (Port Reset), 1 MiB < 2 GiB DMA bounce transfers in 64 KiB TRBs, ring wrap via
 * Link TRBs, BOT STALL recovery, per-device recovery from timeouts (a controller
 * is given up only when that fails), and always leaves every controller stopped
 * and HCRST-reset so LiberNT's usbxhci.sys receives clean hardware.
 */
#include "stub.h"

#define RING_TRBS          256U
#define ER_TRBS            256U
#define MAX_DMA_ALLOCS     128U
#define MAX_USB_LUNS       16U
#define ENUM_TRIES         3
#define SPINUP_US          20000000ULL     /* hard disks need up to 15-20 s from standstill */
#define DMA_MAX_ADDR       0x7FFFFFFFULL   /* Baikal 31-bit (< 2 GiB) DMA ceiling */
#define TRB_MAX_BYTES      65536U          /* max Normal TRB; its buffer must not cross 64 KiB */
#define BOUNCE_BYTES       0x100000U       /* max transfer per SCSI command: one TD of 16 TRBs */
#define USB2_MAX_BYTES     (120U * 1024U)  /* older USB 2 bridges fail above this, as in Linux */

#define USBCMD_RUN         (1U << 0)
#define USBCMD_HCRST       (1U << 1)
#define USBSTS_HALTED      (1U << 0)
#define USBSTS_CNR         (1U << 11)

/* xHCI TRB types */
#define TRB_NORMAL         1U
#define TRB_SETUP          2U
#define TRB_DATA           3U
#define TRB_STATUS         4U
#define TRB_LINK           6U
#define TRB_ENABLE_SLOT    9U
#define TRB_DISABLE_SLOT   10U
#define TRB_ADDR_DEV       11U
#define TRB_CONFIG_EP      12U
#define TRB_EVAL_CTX       13U
#define TRB_RESET_EP       14U
#define TRB_STOP_EP        15U
#define TRB_SET_DEQ        16U
#define TRB_CMD_NOOP       23U
#define TRB_EV_XFER        32U
#define TRB_EV_CMD         33U

/* xHCI TRB control bits */
#define TRB_TC             (1U << 1)
#define TRB_ISP            (1U << 2)
#define TRB_CHAIN          (1U << 4)
#define TRB_IOC            (1U << 5)
#define TRB_IDT            (1U << 6)
#define TRB_BSR            (1U << 9)
#define TRB_DIR_IN         (1U << 16)
#define TRB_TYPE(t)        ((UINT32)(t) << 10)

/* xHCI completion codes */
#define CC_SUCCESS         1U
#define CC_STALL           6U
#define CC_SHORT_PKT       13U
#define CC_CTX_STATE       19U
#define CC_RING_STOPPED    24U
#define CC_CMD_ABORTED     25U

#define CRCR_CA            (1U << 2)
#define CRCR_CRR           (1U << 3)
#define CMD_TIMEOUT_MS     5000ULL

#define MSC_GET_MAX_LUN_TYPE 0xA1U
#define MSC_GET_MAX_LUN      0xFEU

#define EP_RUNNING         1U
#define EP_HALTED          2U
#define EP_STOPPED         3U
#define EP_ERROR           4U

/* PORTSC bits: preserve PP (9) & PIC (15:14); never write 1 to PED (1)! */
#define PORTSC_CCS         (1U << 0)
#define PORTSC_PED         (1U << 1)
#define PORTSC_PR          (1U << 4)
#define PORTSC_PLS(v)      (((v) >> 5) & 0xFU)
#define PORTSC_PP          (1U << 9)
#define PORTSC_SPEED(v)    (((v) >> 10) & 0xFU)
#define PORTSC_CSC         (1U << 17)
#define PORTSC_PRC         (1U << 21)
#define PORTSC_WPR         (1U << 31)
#define PORTSC_RO_PRESERVE ((1U << 9) | (3U << 14))
#define PORTSC_W1C_MASK    (0x7FU << 17)   /* CSC..CEC */
#define PLS_POLLING        7U
#define PLS_RECOVERY       8U

typedef struct {
    UINT64 param;
    UINT32 status;
    UINT32 ctrl;
} __attribute__((packed)) xhci_trb_t;
_Static_assert(sizeof(xhci_trb_t) == 16, "xHCI TRB size");

typedef struct {
    UINT64 base;
    UINT32 size;
    UINT32 rsvd;
} __attribute__((packed)) xhci_erst_t;
_Static_assert(sizeof(xhci_erst_t) == 16, "xHCI ERST entry size");

typedef struct {
    UINT64 phys;
    xhci_trb_t *trbs;
    UINT32 enq;
    UINT32 pcs;
} xhci_ring_t;

typedef struct {
    EFI_PHYSICAL_ADDRESS addr;
    UINTN pages;
} dma_alloc_t;

typedef struct usb_pending_device usb_pending_device_t;

typedef struct {
    const char *name;
    UINTN index;                /* in usb_xhci_list() */
    UINT64 base, op, rt, ir0, db;
    UINT32 max_ports, slots_en, sp_cnt, csz, ppc, ctx_sz, version;

    UINT64 dcbaa_phys;
    UINT64 *dcbaa;
    xhci_ring_t cmd;

    UINT64 er_phys;
    volatile xhci_trb_t *er;
    UINT32 er_deq, er_ccs;
    UINT64 erst_phys;

    UINT64 in_ctx_phys;
    UINT8 *in_ctx;

    UINT64 ctrl_phys;
    UINT8 *ctrl_buf;

    UINT64 bounce_phys;
    UINT8 *bounce_buf;

    dma_alloc_t allocs[MAX_DMA_ALLOCS];
    UINTN nallocs;
    int failed, shutdown;

    UINT64 probed_ports;
    UINT64 connected_at[64];
    UINT32 disks;
    usb_pending_device_t *pending;
} xhci_hc_t;

typedef struct {
    xhci_hc_t *hc;
    UINT32 slot_id;
    UINT32 port;
    UINT32 speed;
    UINT32 ep0_mps;
    UINT64 dev_ctx_phys;
    UINT8 *dev_ctx;
    xhci_ring_t ep0;

    /* Mass Storage BOT state */
    UINT8 iface_num;
    UINT8 ep_in_addr, ep_out_addr;
    UINT32 dci_in, dci_out;
    UINT16 ep_in_mps, ep_out_mps;
    UINT8 ep_in_burst, ep_out_burst;
    xhci_ring_t in_ring, out_ring;
    UINT32 cbw_tag;
    UINT8 lun;
    UINT8 small_io;     /* a read or write failed: keep commands small */
    UINT8 failed;       /* BOT reset recovery failed; BlockIo Reset() may retry */
} usb_msc_t;

typedef struct {
    UINT32 sig;
    UINT32 tag;
    UINT32 xfer_len;
    UINT8 flags;
    UINT8 lun;
    UINT8 cb_len;
    UINT8 cb[16];
} __attribute__((packed)) bot_cbw_t;
_Static_assert(sizeof(bot_cbw_t) == 31, "CBW size");

typedef struct {
    UINT32 sig;
    UINT32 tag;
    UINT32 residue;
    UINT8 status;
} __attribute__((packed)) bot_csw_t;
_Static_assert(sizeof(bot_csw_t) == 13, "CSW size");

/* ---- MMIO, barriers & DMA helpers ---- */

static inline UINT64 mmio_va(UINT64 phys) { return g_uc_alias ? g_uc_alias + phys : phys; }
static inline UINT32 rd32(UINT64 phys) { return mmio_read32(mmio_va(phys)); }
static inline void wr32(UINT64 phys, UINT32 v) { mmio_write32(mmio_va(phys), v); }
static inline void wr64(UINT64 phys, UINT64 v)
{
    wr32(phys, (UINT32)v);
    wr32(phys + 4, (UINT32)(v >> 32));
}
static inline void mb_full(void) { __asm__ volatile("mfence" ::: "memory"); }
static inline void mb_load(void) { __asm__ volatile("lfence" ::: "memory"); }

static UINT16 le16(const UINT8 *p) { return (UINT16)p[0] | ((UINT16)p[1] << 8); }
static UINT32 be32(const UINT8 *p)
{
    return ((UINT32)p[0] << 24) | ((UINT32)p[1] << 16) | ((UINT32)p[2] << 8) | p[3];
}
static UINT64 be64(const UINT8 *p) { return ((UINT64)be32(p) << 32) | be32(p + 4); }

static int wait32(UINT64 phys, UINT32 mask, UINT32 want, UINT64 ms)
{
    UINT64 t0 = rdtsc(), lim = tsc_us(ms * 1000ULL);
    while ((rd32(phys) & mask) != want) {
        if (rdtsc() - t0 > lim)
            return 0;
        uart_poll();
        cpu_relax();
    }
    return 1;
}

static UINT64 dma_alloc_low(xhci_hc_t *hc, UINTN pages)
{
    EFI_PHYSICAL_ADDRESS a = DMA_MAX_ADDR;
    if (hc->nallocs >= MAX_DMA_ALLOCS)
        return 0;
    if (EFI_ERROR(mm_alloc_pages(AllocateMaxAddress, EfiBootServicesData, pages, &a)))
        return 0;
    memset((void *)(UINTN)a, 0, pages * 4096ULL);
    hc->allocs[hc->nallocs].addr = a;
    hc->allocs[hc->nallocs].pages = pages;
    hc->nallocs++;
    return a;
}

/* ---- Ring helpers ---- */

static int ring_init(xhci_hc_t *hc, xhci_ring_t *r)
{
    UINT64 p = dma_alloc_low(hc, 1);
    if (!p)
        return -1;
    r->phys = p;
    r->trbs = (xhci_trb_t *)(UINTN)p;
    r->enq = 0;
    r->pcs = 1;
    return 0;
}

/* Bit 0 of ctrl withholds the TRB from the controller until its cycle bit is flipped. */
static UINT64 ring_push(xhci_ring_t *r, UINT64 param, UINT32 status, UINT32 ctrl)
{
    UINT32 idx = r->enq;
    xhci_trb_t *t = &r->trbs[idx];
    UINT64 phys = r->phys + (UINT64)idx * sizeof(xhci_trb_t);

    t->param = param;
    t->status = status;
    __asm__ volatile("" ::: "memory");
    t->ctrl = ctrl ^ r->pcs;

    r->enq++;
    if (r->enq == RING_TRBS - 1) {
        xhci_trb_t *link = &r->trbs[RING_TRBS - 1];
        link->param = r->phys;
        link->status = 0;
        __asm__ volatile("" ::: "memory");
        /* A Link inside a TD carries the chain bit too (xHCI 4.11.5.1). */
        link->ctrl = TRB_TYPE(TRB_LINK) | TRB_TC | (ctrl & TRB_CHAIN) | r->pcs;
        r->enq = 0;
        r->pcs ^= 1U;
    }
    return phys;
}

/* Enqueue position and cycle state, as TR Dequeue Pointer fields want it. */
static UINT64 ring_enq_ptr(const xhci_ring_t *r)
{
    return (r->phys + (UINT64)r->enq * sizeof(xhci_trb_t)) | r->pcs;
}

static void ring_doorbell(xhci_hc_t *hc, UINT32 slot, UINT32 target)
{
    mb_full();
    wr32(hc->db + (UINT64)slot * 4ULL, target);
}

static int xhci_fault(xhci_hc_t *hc, const char *what)
{
    if (!hc->failed)
        kprintf("usbboot: %s: %s; controller unavailable until reset\n", hc->name, what);
    hc->failed = 1;
    return -1;
}

/* ---- Event polling & Command execution ---- */

static UINT64 deadline_ms(UINT64 ms) { return rdtsc() + tsc_us(ms * 1000ULL); }

/* Next event ring entry, or 0 once the deadline has passed with none pending. */
static int poll_event(xhci_hc_t *hc, xhci_trb_t *ev, UINT64 deadline)
{
    for (;;) {
        volatile xhci_trb_t *e = &hc->er[hc->er_deq];
        UINT32 ctrl = e->ctrl;
        if ((ctrl & 1U) == hc->er_ccs) {
            mb_load();
            ev->param = e->param;
            ev->status = e->status;
            ev->ctrl = ctrl;

            hc->er_deq++;
            if (hc->er_deq == ER_TRBS) {
                hc->er_deq = 0;
                hc->er_ccs ^= 1U;
            }
            wr64(hc->ir0 + 0x18, (hc->er_phys + (UINT64)hc->er_deq * 16ULL) | (1ULL << 3));
            if (rd32(hc->op + 4) & (1U << 3))
                wr32(hc->op + 4, 1U << 3);
            if (rd32(hc->ir0) & 1U)
                wr32(hc->ir0, 1U);
            return 1;
        }
        if ((INT64)(rdtsc() - deadline) > 0)
            return 0;
        uart_poll();
        cpu_relax();
    }
}

/* Wait for the completion of the command TRB at cmd_phys (0: any); returns its code or 0. */
static UINT32 wait_cmd(xhci_hc_t *hc, UINT64 cmd_phys, UINT32 *slot_out)
{
    UINT64 end = deadline_ms(CMD_TIMEOUT_MS);
    xhci_trb_t ev;

    while (poll_event(hc, &ev, end)) {
        if (((ev.ctrl >> 10) & 0x3FU) != TRB_EV_CMD)
            continue;
        UINT32 cc = (ev.status >> 24) & 0xFFU;
        /* Command Ring Stopped carries the dequeue pointer, which may equal cmd_phys. */
        if (cmd_phys ? (cc != CC_RING_STOPPED && (ev.param & ~0xFULL) == cmd_phys) : 1) {
            if (slot_out)
                *slot_out = ev.ctrl >> 24;
            return cc;
        }
    }
    return 0;
}

/*
 * Run one command and return its completion code. A command that does not
 * complete is aborted (xHCI 4.6.1.2) and reported as CC_CMD_ABORTED; only a
 * command ring that cannot be stopped fails the controller (returns 0).
 */
static UINT32 xhci_cmd(xhci_hc_t *hc, UINT64 param, UINT32 ctrl, UINT32 *slot_out)
{
    if (hc->failed)
        return 0;
    xhci_trb_t *trb = &hc->cmd.trbs[hc->cmd.enq];
    UINT64 cmd_phys = ring_push(&hc->cmd, param, 0, ctrl);

    ring_doorbell(hc, 0, 0);
    UINT32 cc = wait_cmd(hc, cmd_phys, slot_out);
    if (cc)
        return cc;

    kprintf("usbboot: %s: command %u timed out, aborting it\n", hc->name, (ctrl >> 10) & 0x3FU);
    if (rd32(hc->op + 0x18) & CRCR_CRR) {
        UINT32 done = CC_CMD_ABORTED;
        /* The pointer is ignored while the ring runs, but some controllers need all 64 bits. */
        wr64(hc->op + 0x18, hc->cmd.phys | CRCR_CA);
        /* The command may still have completed normally before the abort. */
        UINT32 slot = 0;
        while ((cc = wait_cmd(hc, 0, &slot)) != 0 && cc != CC_RING_STOPPED) {
            done = cc;
            if (slot_out)
                *slot_out = slot;
        }
        if (!(rd32(hc->op + 0x18) & CRCR_CRR)) {
            /* Never let the restarted ring execute it again. */
            trb->ctrl = TRB_TYPE(TRB_CMD_NOOP) | (trb->ctrl & 1U);
            return done;
        }
    }
    xhci_fault(hc, "command ring did not stop");
    return 0;
}

/* ---- Controller init & clean teardown ---- */

EFI_STATUS usb_xhci_reset(const char *name, UINT64 op)
{
    const char *phase = "ready before stop";
    UINT32 cmd;

    if (!wait32(op + 4, USBSTS_CNR, 0, 1000))
        goto failed;
    cmd = rd32(op);
    if (cmd & USBCMD_RUN)
        wr32(op, cmd & ~USBCMD_RUN);
    phase = "halted";
    if (!wait32(op + 4, USBSTS_HALTED, USBSTS_HALTED, 50) || rd32(op + 4) == 0xFFFFFFFFU)
        goto failed;
    wr32(op, rd32(op) | USBCMD_HCRST);
    if (g_ps4_sb)
        udelay(1000);
    phase = "HCRST clear";
    if (!wait32(op, USBCMD_HCRST, 0, 1000))
        goto failed;
    phase = "ready after reset";
    if (!wait32(op + 4, USBSTS_CNR | USBSTS_HALTED, USBSTS_HALTED, 1000))
        goto failed;
    wr64(op + 0x30, 0);
    wr64(op + 0x18, 0);
    wr32(op + 0x38, 0);
    return EFI_SUCCESS;

failed:
    kprintf("usb: %s: xHCI reset failed waiting for %s (USBCMD %08x USBSTS %08x)\n",
            name, phase, rd32(op), rd32(op + 4));
    return EFI_DEVICE_ERROR;
}

/* Free every DMA buffer allocated after the first `keep`. */
static void xhci_free_dma(xhci_hc_t *hc, UINTN keep)
{
    while (hc->nallocs > keep) {
        const dma_alloc_t *a = &hc->allocs[--hc->nallocs];
        if (EFI_ERROR(mm_free_pages(a->addr, a->pages)))
            kprintf("usbboot: %s: could not free DMA buffer at 0x%lx\n", hc->name, a->addr);
    }
}

static EFI_STATUS xhci_teardown(xhci_hc_t *hc)
{
    EFI_STATUS st = usb_xhci_reset(hc->name, hc->op);
    if (!EFI_ERROR(st))
        xhci_free_dma(hc, 0);
    return st;
}

/* Discovery has already reset the controller. Do not restart link training. */
static EFI_STATUS xhci_init(xhci_hc_t *hc, const char *name, UINT64 base)
{
    UINT32 cap, hcs1, hcs2, hcc1;

    memset(hc, 0, sizeof(*hc));
    hc->name = name;
    hc->base = base;
    cap = rd32(base);
    if (cap == 0xFFFFFFFFU || !(cap & 0xFFU))
        return EFI_UNSUPPORTED;
    hcs1 = rd32(base + 4);
    hcs2 = rd32(base + 8);
    hcc1 = rd32(base + 0x10);

    hc->version = cap >> 16;
    hc->op = base + (cap & 0xFFU);
    hc->db = base + (rd32(base + 0x14) & ~3U);
    hc->rt = base + (rd32(base + 0x18) & ~0x1FU);
    hc->ir0 = hc->rt + 0x20;
    hc->max_ports = MIN(hcs1 >> 24, 64U);
    hc->slots_en = MIN(hcs1 & 0xFFU, 32U);
    hc->sp_cnt = (((hcs2 >> 21) & 0x1FU) << 5) | (hcs2 >> 27);
    hc->csz = (hcc1 >> 2) & 1U;
    hc->ppc = (hcc1 >> 3) & 1U;
    hc->ctx_sz = hc->csz ? 64U : 32U;

    if (!hc->max_ports || !hc->slots_en)
        return EFI_UNSUPPORTED;
    if ((rd32(hc->op + 4) & (USBSTS_CNR | USBSTS_HALTED)) != USBSTS_HALTED) {
        kprintf("usbboot: %s: controller is not halted and ready after discovery\n", name);
        return EFI_DEVICE_ERROR;
    }

    hc->dcbaa_phys = dma_alloc_low(hc, 1);
    hc->er_phys = dma_alloc_low(hc, 1);
    hc->erst_phys = dma_alloc_low(hc, 1);
    hc->in_ctx_phys = dma_alloc_low(hc, 1);
    hc->ctrl_phys = dma_alloc_low(hc, 1);
    UINT64 raw_bounce = dma_alloc_low(hc, (BOUNCE_BYTES + TRB_MAX_BYTES) >> 12);
    if (!hc->dcbaa_phys || !hc->er_phys || !hc->erst_phys ||
        !hc->in_ctx_phys || !hc->ctrl_phys || !raw_bounce ||
        ring_init(hc, &hc->cmd) != 0)
        goto no_memory;

    hc->dcbaa = (UINT64 *)(UINTN)hc->dcbaa_phys;
    hc->er = (volatile xhci_trb_t *)(UINTN)hc->er_phys;
    hc->er_deq = 0;
    hc->er_ccs = 1;
    hc->in_ctx = (UINT8 *)(UINTN)hc->in_ctx_phys;
    hc->ctrl_buf = (UINT8 *)(UINTN)hc->ctrl_phys;
    hc->bounce_phys = ALIGN_UP(raw_bounce, (UINT64)TRB_MAX_BYTES);
    hc->bounce_buf = (UINT8 *)(UINTN)hc->bounce_phys;

    /* Scratchpad buffers required by Baikal (sp=1) and spec-compliant HCs. */
    if (hc->sp_cnt > 0) {
        UINTN arr_pages = (hc->sp_cnt * 8U + 4095U) >> 12;
        UINT64 sp_arr_phys = dma_alloc_low(hc, arr_pages);
        UINT64 sp_buf_phys = dma_alloc_low(hc, hc->sp_cnt);
        if (!sp_arr_phys || !sp_buf_phys)
            goto no_memory;
        UINT64 *arr = (UINT64 *)(UINTN)sp_arr_phys;
        for (UINT32 i = 0; i < hc->sp_cnt; i++)
            arr[i] = sp_buf_phys + (UINT64)i * 4096ULL;
        hc->dcbaa[0] = sp_arr_phys;
    }

    xhci_erst_t *erst = (xhci_erst_t *)(UINTN)hc->erst_phys;
    erst[0].base = hc->er_phys;
    erst[0].size = ER_TRBS;
    erst[0].rsvd = 0;
    mb_full();

    wr32(hc->op + 0x38, hc->slots_en);
    wr32(hc->op + 0x14, 0);
    wr64(hc->op + 0x30, hc->dcbaa_phys);
    wr64(hc->op + 0x18, hc->cmd.phys | 1ULL);

    wr32(hc->ir0 + 0x08, 1);
    wr64(hc->ir0 + 0x18, hc->er_phys | (1ULL << 3));
    wr64(hc->ir0 + 0x10, hc->erst_phys);
    wr32(hc->ir0 + 0x04, 0);
    wr32(hc->ir0 + 0x00, 1);

    /* Clear latched status bits, then start the controller (polled: INTE=0). */
    wr32(hc->op + 4, (1U << 2) | (1U << 3) | (1U << 4));
    mb_full();
    wr32(hc->op, USBCMD_RUN);
    if (!wait32(hc->op + 4, USBSTS_HALTED, 0, 50)) {
        EFI_STATUS st = xhci_teardown(hc);
        return EFI_ERROR(st) ? st : EFI_TIMEOUT;
    }

    /* Power on root-hub ports if Port Power Control is implemented. */
    if (hc->ppc) {
        for (UINT32 p = 1; p <= hc->max_ports; p++) {
            UINT64 psc = hc->op + 0x400 + 0x10ULL * (p - 1);
            UINT32 v = rd32(psc);
            if (!(v & PORTSC_PP))
                wr32(psc, (v & PORTSC_RO_PRESERVE) | PORTSC_PP);
        }
    }
    return EFI_SUCCESS;

no_memory:
    xhci_free_dma(hc, 0);         /* no rings published to hardware yet */
    return EFI_OUT_OF_RESOURCES;
}

/* ---- Control & Bulk transfers ---- */

static void disable_slot(xhci_hc_t *hc, UINT32 slot_id)
{
    if (!slot_id || hc->failed)
        return;
    /* Without this completion the controller may still use the device's buffers. */
    if (xhci_cmd(hc, 0, TRB_TYPE(TRB_DISABLE_SLOT) | (slot_id << 24), NULL) != CC_SUCCESS) {
        xhci_fault(hc, "Disable Slot failed");
        return;
    }
    hc->dcbaa[slot_id] = 0;
}

static int dev_gone(const usb_msc_t *dev)
{
    return dev->hc->failed || dev->failed || !dev->slot_id;
}

/* Last resort for one device: take its slot away, so the controller drops its DMA. */
static int dev_drop(usb_msc_t *dev, const char *what)
{
    if (!dev->hc->failed && dev->slot_id)
        kprintf("usbboot: %s: root port %u: %s; device disabled\n", dev->hc->name, dev->port, what);
    disable_slot(dev->hc, dev->slot_id);
    dev->slot_id = 0;
    return -1;
}

/* Stop an endpoint in any state. On success the controller owns none of its TRBs. */
static int xhci_quiesce_ep(usb_msc_t *dev, UINT32 dci)
{
    xhci_hc_t *hc = dev->hc;
    const volatile UINT32 *ctx = (const volatile UINT32 *)(dev->dev_ctx + dci * hc->ctx_sz);

    /* The endpoint may halt or stop by itself under the command (Context State Error). */
    for (int tries = 0; tries < 4; tries++) {
        UINT32 state = *ctx & 7U;
        if (state == EP_STOPPED || state == EP_ERROR)
            return 0;
        if (state != EP_RUNNING && state != EP_HALTED)
            break;
        UINT32 type = state == EP_HALTED ? TRB_RESET_EP : TRB_STOP_EP;
        UINT32 cc = xhci_cmd(hc, 0, TRB_TYPE(type) | (dci << 16) | (dev->slot_id << 24), NULL);
        if (cc != CC_SUCCESS && cc != CC_CTX_STATE)
            break;
    }
    return dev_drop(dev, "endpoint did not stop");
}

/* Discard everything queued on an endpoint and leave it ready for new transfers. */
static int xhci_recover_ep(usb_msc_t *dev, const xhci_ring_t *ring, UINT32 dci)
{
    if (xhci_quiesce_ep(dev, dci))
        return -1;
    if (xhci_cmd(dev->hc, ring_enq_ptr(ring), TRB_TYPE(TRB_SET_DEQ) | (dci << 16) | (dev->slot_id << 24), NULL) != CC_SUCCESS)
        return dev_drop(dev, "Set TR Dequeue Pointer failed");
    return 0;
}

static void xhci_log_ep0_request(const usb_msc_t *dev, UINT64 setup)
{
    BOOT_INFO("usbboot: %s: root port %u slot %u EP0 request\n", dev->hc->name, dev->port, dev->slot_id);
    BOOT_INFO("usbboot:   bmRequestType=%02x bRequest=%02x wValue=%04x wIndex=%04x wLength=%u\n",
            (UINT32)setup & 0xFFU, (UINT32)(setup >> 8) & 0xFFU, (UINT32)(setup >> 16) & 0xFFFFU,
            (UINT32)(setup >> 32) & 0xFFFFU, (UINT32)(setup >> 48));
}

static int xhci_ctrl_xfer(usb_msc_t *dev, UINT8 bmReqType, UINT8 bReq, UINT16 wVal, UINT16 wIdx,
                          void *buf, UINT16 wLen, UINT32 *actual_out)
{
    xhci_hc_t *hc = dev->hc;
    int is_in = (bmReqType & 0x80U) != 0;
    UINT32 trt = wLen == 0 ? 0U : (is_in ? 3U : 2U);
    UINT64 setup = (UINT64)bmReqType | ((UINT64)bReq << 8) | ((UINT64)wVal << 16) |
                   ((UINT64)wIdx << 32) | ((UINT64)wLen << 48);
    UINT64 setup_phys, data_phys = 0, status_phys;
    UINT32 data_res = 0;

    if (dev_gone(dev) || wLen > 4096)
        return -1;
    if (wLen && !is_in && buf)
        memcpy(hc->ctrl_buf, buf, wLen);

    setup_phys = ring_push(&dev->ep0, setup, 8U, TRB_TYPE(TRB_SETUP) | TRB_IDT | (trt << 16));
    if (wLen) {
        UINT32 dc = TRB_TYPE(TRB_DATA) | (is_in ? (TRB_DIR_IN | TRB_ISP) : 0U);
        data_phys = ring_push(&dev->ep0, hc->ctrl_phys, wLen, dc);
    }
    UINT32 sc = TRB_TYPE(TRB_STATUS) | TRB_IOC | ((wLen && is_in) ? 0U : TRB_DIR_IN);
    status_phys = ring_push(&dev->ep0, 0, 0, sc);

    ring_doorbell(hc, dev->slot_id, 1);

    UINT64 end = deadline_ms(3000);
    xhci_trb_t ev;
    while (poll_event(hc, &ev, end)) {
        UINT32 type = (ev.ctrl >> 10) & 0x3FU;
        UINT32 slot = (ev.ctrl >> 24) & 0xFFU;
        UINT32 dci = (ev.ctrl >> 16) & 0x1FU;
        if (type != TRB_EV_XFER || slot != dev->slot_id || dci != 1)
            continue;
        if (ev.param != setup_phys && ev.param != status_phys && (!data_phys || ev.param != data_phys))
            continue;

        UINT32 cc = (ev.status >> 24) & 0xFFU;
        UINT32 res = ev.status & 0xFFFFFFU;
        if (data_phys && ev.param == data_phys && cc == CC_SHORT_PKT) {
            data_res = res;
            continue;   /* Status Stage TRB still executes and posts its own event */
        }
        if (ev.param == status_phys && (cc == CC_SUCCESS || cc == CC_SHORT_PKT)) {
            UINT32 got = wLen >= data_res ? wLen - data_res : 0;
            if (wLen && is_in && buf && got)
                memcpy(buf, hc->ctrl_buf, got);
            if (actual_out)
                *actual_out = got;
            return 0;
        }
        /* Any error halts EP0 (e.g. STALL on optional GET_MAX_LUN). */
        int ret = -1;
        if (xhci_recover_ep(dev, &dev->ep0, 1) == 0 && cc == CC_STALL) {
            ret = -(int)CC_STALL;
            if (bmReqType == MSC_GET_MAX_LUN_TYPE && bReq == MSC_GET_MAX_LUN && wVal == 0 && wLen == 1)
                return ret;
        }
        xhci_log_ep0_request(dev, setup);
        const char *stage = ev.param == setup_phys ? "setup" : (ev.param == status_phys ? "status" : "data");
        kprintf("usbboot:   %s stage failed (cc %u)\n", stage, cc);
        return ret;
    }
    xhci_log_ep0_request(dev, setup);
    kprintf("usbboot:   control transfer timed out (stage unknown)\n");
    (void)xhci_recover_ep(dev, &dev->ep0, 1);
    return -1;
}

/* One TD for up to BOUNCE_BYTES; a buffer longer than one TRB must be 64 KiB aligned. */
static int xhci_bulk_xfer(usb_msc_t *dev, int is_in, UINT64 buf_phys, UINT32 len,
                          UINT32 *cc_out, UINT32 *actual_out, UINT64 timeout_ms)
{
    xhci_hc_t *hc = dev->hc;
    xhci_ring_t *r = is_in ? &dev->in_ring : &dev->out_ring;
    UINT32 dci = is_in ? dev->dci_in : dev->dci_out;
    UINT32 mps = is_in ? dev->ep_in_mps : dev->ep_out_mps;

    if (dev_gone(dev) || len > BOUNCE_BYTES)
        return -1;
    UINT32 first = r->enq, off = 0;
    do {
        UINT32 n = MIN(len - off, TRB_MAX_BYTES), left = len - off - n;
        /* TD Size: packets after this TRB, or KiB including it before xHCI 1.0. */
        UINT32 td_size = !left ? 0 : hc->version >= 0x100 ? (left + mps - 1) / mps : (len - off) >> 10;
        ring_push(r, buf_phys + off, n | (MIN(td_size, 31U) << 17),
                  TRB_TYPE(TRB_NORMAL) | (is_in ? TRB_ISP : 0U) | (left ? TRB_CHAIN : TRB_IOC) | !off);
        off += n;
    } while (off < len);
    /* Hand over the first TRB last: the controller must never see half a TD. */
    __asm__ volatile("" ::: "memory");
    r->trbs[first].ctrl ^= 1U;
    ring_doorbell(hc, dev->slot_id, dci);

    UINT64 end = deadline_ms(timeout_ms);
    xhci_trb_t ev;
    while (poll_event(hc, &ev, end)) {
        UINT32 type = (ev.ctrl >> 10) & 0x3FU;
        UINT32 slot = (ev.ctrl >> 24) & 0xFFU;
        UINT32 edci = (ev.ctrl >> 16) & 0x1FU;
        if (type != TRB_EV_XFER || slot != dev->slot_id || edci != dci)
            continue;
        /* The event names the TRB that ended the transfer; those before it are complete. */
        UINT64 idx = (ev.param - r->phys) / sizeof(xhci_trb_t);
        if (idx >= RING_TRBS - 1)
            continue;
        UINT32 start = (((UINT32)idx + RING_TRBS - 1 - first) % (RING_TRBS - 1)) * TRB_MAX_BYTES;
        if (start && start >= len)
            continue;       /* late second event of an earlier short TD */
        UINT32 n = MIN(len - start, TRB_MAX_BYTES), res = ev.status & 0xFFFFFFU;
        if (cc_out)
            *cc_out = (ev.status >> 24) & 0xFFU;
        if (actual_out)
            *actual_out = start + (n >= res ? n - res : 0);
        return 0;
    }
    kprintf("usbboot: %s: root port %u: bulk %s transfer timed out\n", hc->name, dev->port,
            is_in ? "IN" : "OUT");
    (void)xhci_recover_ep(dev, r, dci);     /* the shared buffers must be free again */
    return -1;
}

/* ---- BOT Mass Storage + SCSI ---- */

/* (Re)configure both bulk endpoints at their rings' enqueue positions. */
static int configure_bulk_eps(usb_msc_t *dev, int again)
{
    xhci_hc_t *hc = dev->hc;
    UINT32 *icc = (UINT32 *)hc->in_ctx;
    UINT32 *sc = (UINT32 *)(hc->in_ctx + hc->ctx_sz);
    UINT32 eps = (1U << dev->dci_in) | (1U << dev->dci_out);

    memset(hc->in_ctx, 0, 4096);
    /* Drop + Add also clears the host's data toggles and sequence numbers. */
    icc[0] = again ? eps : 0;
    icc[1] = (1U << 0) | eps;
    memcpy(sc, dev->dev_ctx, hc->ctx_sz);
    sc[0] = (sc[0] & ~(0x1FU << 27)) | (MAX(dev->dci_in, dev->dci_out) << 27);
    sc[3] = 0;

    for (int is_in = 0; is_in < 2; is_in++) {
        const xhci_ring_t *r = is_in ? &dev->in_ring : &dev->out_ring;
        UINT32 *ep = (UINT32 *)(hc->in_ctx + (1U + (is_in ? dev->dci_in : dev->dci_out)) * hc->ctx_sz);
        UINT32 burst = is_in ? dev->ep_in_burst : dev->ep_out_burst;
        UINT32 mps = is_in ? dev->ep_in_mps : dev->ep_out_mps;
        UINT64 deq = ring_enq_ptr(r);
        ep[1] = (3U << 1) | ((is_in ? 6U : 2U) << 3) | (burst << 8) | (mps << 16);
        ep[2] = (UINT32)deq;
        ep[3] = (UINT32)(deq >> 32);
        ep[4] = 3072U;
    }
    return xhci_cmd(hc, hc->in_ctx_phys, TRB_TYPE(TRB_CONFIG_EP) | (dev->slot_id << 24), NULL) ==
           CC_SUCCESS ? 0 : -1;
}

static int clear_ep_halt(usb_msc_t *dev, UINT8 ep_addr)
{
    return xhci_ctrl_xfer(dev, 0x02, 0x01, 0, ep_addr, NULL, 0, NULL);
}

/* After a STALL: Reset Endpoint clears the host's toggle, CLEAR_FEATURE the device's. */
static int bot_clear_halt(usb_msc_t *dev, int is_in)
{
    if (xhci_recover_ep(dev, is_in ? &dev->in_ring : &dev->out_ring, is_in ? dev->dci_in : dev->dci_out))
        return -1;
    return clear_ep_halt(dev, is_in ? dev->ep_in_addr : dev->ep_out_addr);
}

/* BOT reset recovery (BOT 5.3.4), from any state of the two bulk endpoints. */
static int bot_reset(usb_msc_t *dev)
{
    for (int tries = 0; tries < 2 && !dev_gone(dev); tries++) {
        if (tries)
            udelay(100000);
        if (xhci_quiesce_ep(dev, dev->dci_in) || xhci_quiesce_ep(dev, dev->dci_out))
            return -1;
        if (configure_bulk_eps(dev, 1))
            return dev_drop(dev, "cannot reconfigure the bulk endpoints");
        if (xhci_ctrl_xfer(dev, 0x21, 0xFF, 0, dev->iface_num, NULL, 0, NULL) == 0 &&
            clear_ep_halt(dev, dev->ep_in_addr) == 0 && clear_ep_halt(dev, dev->ep_out_addr) == 0)
            return 0;
    }
    return -1;
}

static int bot_fail(usb_msc_t *dev)
{
    if (!dev_gone(dev) && bot_reset(dev)) {
        kprintf("usbboot: %s: root port %u: BOT Mass Storage Reset failed\n", dev->hc->name, dev->port);
        dev->failed = 1;
    }
    return -1;    /* the command failed even if recovery succeeded */
}

static int bot_finish_data(const bot_csw_t *csw, UINT32 len, UINT32 transferred,
                           const void *bounce, void *data_in, UINT32 *actual)
{
    if (csw->status != 0)
        return 0;               /* caller may request sense data */
    UINT32 useful = MIN(transferred, len - csw->residue);

    if (actual)
        *actual = useful;
    else if (useful != len)
        return -1;              /* block I/O requires an exact transfer */
    if (data_in && useful)
        memcpy(data_in, bounce, useful);
    return 0;
}

/* Time for the data stage and again for the status: the device works in either one. */
static UINT64 scsi_timeout_ms(UINT8 opcode)
{
    switch (opcode) {
    case 0x35:                                      /* SYNCHRONIZE CACHE */
        return 60000;
    case 0x1B:                                      /* START STOP UNIT */
    case 0x28: case 0x2A: case 0x88: case 0x8A:     /* READ, WRITE: a sleeping disk spins up */
        return 30000;
    default:
        return 10000;
    }
}

static int bot_cmd(usb_msc_t *dev, const UINT8 *cdb, UINT8 cdb_len, int is_in,
                   void *data_buf, UINT32 data_len, UINT8 *csw_status, UINT32 *actual)
{
    xhci_hc_t *hc = dev->hc;
    bot_cbw_t *cbw = (bot_cbw_t *)hc->ctrl_buf;
    bot_csw_t *csw = (bot_csw_t *)(hc->ctrl_buf + 64);
    UINT32 cc = 0, got = 0, data_got = 0;
    UINT32 tag;
    UINT64 timeout = scsi_timeout_ms(cdb[0]);

    if (dev_gone(dev) || data_len > BOUNCE_BYTES || cdb_len > 16)
        return -1;
    tag = ++dev->cbw_tag;
    if (actual)
        *actual = 0;

    memset(cbw, 0, sizeof(*cbw));
    cbw->sig = 0x43425355U;
    cbw->tag = tag;
    cbw->xfer_len = data_len;
    cbw->flags = is_in ? 0x80U : 0x00U;
    cbw->lun = dev->lun;
    cbw->cb_len = cdb_len;
    memcpy(cbw->cb, cdb, cdb_len);

    if (xhci_bulk_xfer(dev, 0, hc->ctrl_phys, sizeof(*cbw), &cc, &got, 5000) || cc != CC_SUCCESS || got != sizeof(*cbw))
        return bot_fail(dev);

    int data_stalled = 0;
    if (data_len > 0) {
        if (!is_in && data_buf)
            memcpy(hc->bounce_buf, data_buf, data_len);
        if (xhci_bulk_xfer(dev, is_in, hc->bounce_phys, data_len, &cc, &data_got, timeout))
            return bot_fail(dev);
        if (cc == CC_STALL) {
            data_stalled = 1;
            if (bot_clear_halt(dev, is_in))
                return bot_fail(dev);
        } else if (cc != CC_SUCCESS && cc != CC_SHORT_PKT) {
            return bot_fail(dev);
        }
    }

    memset(csw, 0, sizeof(*csw));
    if (xhci_bulk_xfer(dev, 1, hc->ctrl_phys + 64, sizeof(*csw), &cc, &got, timeout))
        return bot_fail(dev);
    if (cc == CC_STALL) {
        if (bot_clear_halt(dev, 1) ||
            xhci_bulk_xfer(dev, 1, hc->ctrl_phys + 64, sizeof(*csw), &cc, &got, timeout))
            return bot_fail(dev);
    }
    if ((cc != CC_SUCCESS && cc != CC_SHORT_PKT) || got != sizeof(*csw) ||
        csw->sig != 0x53425355U || csw->tag != tag) {
        return bot_fail(dev);
    }
    if (csw->status >= 2 || csw->residue > data_len || (data_stalled && csw->status == 0)) {
        return bot_fail(dev);
    }
    if (csw_status)
        *csw_status = csw->status;
    return bot_finish_data(csw, data_len, data_got, hc->bounce_buf, is_in ? data_buf : NULL, actual);
}

static int scsi_request_sense(usb_msc_t *dev, UINT8 sense[18])
{
    UINT8 cdb[6] = { 0x03, 0, 0, 0, 18, 0 };
    UINT8 st = 1;
    UINT32 actual;
    memset(sense, 0, 18);
    if (bot_cmd(dev, cdb, 6, 1, sense, 18, &st, &actual) != 0 || st != 0 || actual < 14)
        return -1;
    return 0;
}

static UINT32 usb_max_bytes(const usb_msc_t *dev)
{
    return dev->small_io ? TRB_MAX_BYTES : dev->speed >= 4 ? BOUNCE_BYTES : USB2_MAX_BYTES;
}

static int usb_rw_blocks(usb_msc_t *dev, UINT32 block_size, UINT64 lba, UINT32 count,
                         void *buf, int is_write)
{
    UINT8 *ptr = buf;

    while (count > 0) {
        UINT32 n = 0, bytes = 0;
        int ok = 0;

        for (int tries = 0; tries < 3 && !dev_gone(dev); tries++) {
            n = MIN(count, usb_max_bytes(dev) / block_size);
            bytes = n * block_size;
            UINT8 st = 1;
            int r;
            if (lba + n <= 0xFFFFFFFFULL) {
                UINT8 cdb[10] = {
                    (UINT8)(is_write ? 0x2A : 0x28), 0,
                    (UINT8)(lba >> 24), (UINT8)(lba >> 16), (UINT8)(lba >> 8), (UINT8)lba,
                    0, (UINT8)(n >> 8), (UINT8)n, 0
                };
                r = bot_cmd(dev, cdb, 10, !is_write, ptr, bytes, &st, NULL);
            } else {
                UINT8 cdb[16] = {
                    (UINT8)(is_write ? 0x8A : 0x88), 0,
                    (UINT8)(lba >> 56), (UINT8)(lba >> 48), (UINT8)(lba >> 40), (UINT8)(lba >> 32),
                    (UINT8)(lba >> 24), (UINT8)(lba >> 16), (UINT8)(lba >> 8), (UINT8)lba,
                    (UINT8)(n >> 24), (UINT8)(n >> 16), (UINT8)(n >> 8), (UINT8)n,
                    0, 0
                };
                r = bot_cmd(dev, cdb, 16, !is_write, ptr, bytes, &st, NULL);
            }
            if (r == 0 && st == 0) {
                ok = 1;
                break;
            }
            if (r == 0 && st == 1) {
                UINT8 sense[18];
                if (scsi_request_sense(dev, sense) == 0 && (sense[2] & 0x0FU) == 0x06)
                    continue;   /* Unit Attention: retry */
            }
            dev->small_io = 1;      /* some bridges cannot take large transfers */
            if (!dev_gone(dev))
                udelay(20000);
        }
        if (!ok)
            return -1;
        lba += n;
        count -= n;
        ptr += bytes;
    }
    return 0;
}

static int usb_read_blocks(blkdev_t *bdev, UINT64 lba, UINT32 count, void *buf)
{
    return usb_rw_blocks(bdev->ctx, bdev->block_size, lba, count, buf, 0);
}

static int usb_flush_blocks(usb_msc_t *dev)
{
    UINT8 cdb[10] = { 0x35, 0, 0, 0, 0, 0, 0, 0, 0, 0 }; /* SYNCHRONIZE CACHE(10) */

    for (int tries = 0; tries < 2; tries++) {
        UINT8 st = 1;
        int r = bot_cmd(dev, cdb, 10, 0, NULL, 0, &st, NULL);
        if (r == 0 && st == 0)
            return 0;
        if (r == 0 && st == 1) {
            UINT8 sense[18];
            if (scsi_request_sense(dev, sense) == 0) {
                UINT8 sk = sense[2] & 0x0FU;
                if (sk == 0x05)
                    return 0;   /* ILLEGAL REQUEST: flash drive has no volatile write cache */
                if (sk == 0x06)
                    continue;   /* Unit Attention: retry */
            }
        }
        break;
    }
    return -1;
}

static int probe_lun_ready(usb_msc_t *dev, UINT64 *block_count_out, UINT32 *block_size_out,
                           int *read_only_out)
{
    UINT8 inq[36], cap[8], st = 1;
    UINT8 cdb_inq[6] = { 0x12, 0, 0, 0, 36, 0 };
    UINT8 cdb_tur[6] = { 0x00, 0, 0, 0, 0, 0 };
    UINT8 cdb_cap[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    UINT64 last_lba = 0;
    UINT32 block_size = 0, actual;

    memset(inq, 0, sizeof(inq));
    if (bot_cmd(dev, cdb_inq, 6, 1, inq, sizeof(inq), &st, &actual) != 0 || st != 0 || actual < 5)
        return 0;
    UINT8 pdt = inq[0] & 0x1FU;
    if (pdt != 0x00 && pdt != 0x0E)
        return 0;

    char vend[9], prod[17];
    memcpy(vend, inq + 8, 8);
    vend[8] = 0;
    memcpy(prod, inq + 16, 16);
    prod[16] = 0;
    BOOT_INFO("usbboot:   LUN %u: \"%s\" \"%s\"\n", dev->lun, vend, prod);

    /* Unit Attention clears quickly; a disk that reports spin-up (02/04) gets much longer. */
    int ready = 0, started = 0, no_medium = 0;
    UINT64 t0 = rdtsc(), limit = tsc_us(1500000);
    while (!dev_gone(dev)) {
        UINT8 sense[18];
        st = 1;
        int r = bot_cmd(dev, cdb_tur, 6, 0, NULL, 0, &st, NULL);
        if (r == 0 && st == 0) {
            ready = 1;
            break;
        }
        if (r == 0 && scsi_request_sense(dev, sense) == 0 && (sense[2] & 0x0FU) == 0x02) {
            if (sense[12] == 0x3A && ++no_medium >= 2)
                break;              /* Medium Not Present */
            if (sense[12] == 0x04) {
                if (limit < tsc_us(SPINUP_US))
                    kprintf("usbboot:   LUN %u is becoming ready, waiting\n", dev->lun);
                limit = tsc_us(SPINUP_US);
                if (sense[13] == 0x02 && !started) {    /* needs an initializing command */
                    UINT8 cdb_start[6] = { 0x1B, 1, 0, 0, 1, 0 };   /* START, IMMED */
                    started = 1;
                    st = 1;
                    if (bot_cmd(dev, cdb_start, 6, 0, NULL, 0, &st, NULL) == 0 && st)
                        (void)scsi_request_sense(dev, sense);
                }
            }
        }
        if (rdtsc() - t0 >= limit)
            break;
        udelay(100000);
    }
    if (!ready) {
        kprintf("usbboot:   LUN %u not ready\n", dev->lun);
        return 0;
    }

    memset(cap, 0, sizeof(cap));
    st = 1;
    if (bot_cmd(dev, cdb_cap, 10, 1, cap, sizeof(cap), &st, NULL) != 0 || st != 0)
        return 0;
    last_lba = be32(cap);
    block_size = be32(cap + 4);
    if (last_lba == 0xFFFFFFFFULL) {
        UINT8 cap16[32];
        UINT8 cdb_cap16[16] = { 0x9E, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0, 0 };
        memset(cap16, 0, sizeof(cap16));
        if (bot_cmd(dev, cdb_cap16, 16, 1, cap16, sizeof(cap16), &st, NULL) == 0 && st == 0) {
            last_lba = be64(cap16);
            block_size = be32(cap16 + 8);
        }
    }
    if (dev_gone(dev))
        return 0;
    if (block_size < 512 || block_size > 4096 || (block_size & (block_size - 1))) {
        kprintf("usbboot:   LUN %u unsupported block size %u\n", dev->lun, block_size);
        return 0;
    }

    UINT64 block_count = last_lba + 1ULL;
    UINT8 mode_sense[4] = { 0 };
    UINT8 cdb_mode[6] = { 0x1A, 0x08, 0x3F, 0, sizeof(mode_sense), 0 };
    UINT32 mode_actual = 0;
    int read_only = 0;
    st = 1;
    if (bot_cmd(dev, cdb_mode, 6, 1, mode_sense, sizeof(mode_sense), &st, &mode_actual) == 0 &&
        st == 0 && mode_actual >= 3)
        read_only = !!(mode_sense[2] & 0x80U);
    else if (!dev_gone(dev) && st == 1) {
        UINT8 sense[18];
        (void)scsi_request_sense(dev, sense);
    }
    if (dev_gone(dev))
        return 0;
    BOOT_INFO("usbboot:   capacity: %lu MiB (%lu blocks x %u B)\n",
            (block_count * block_size) >> 20, block_count, block_size);
    *block_count_out = block_count;
    *block_size_out = block_size;
    *read_only_out = read_only;
    return 1;
}

static int probe_lun_and_load(usb_msc_t *dev, const char *wim_path, int ramimg)
{
    static const char *const default_wim_paths[] = {
        "\\boot.wim",
        "\\2-libernt\\boot.wim",
        "\\libernt\\boot.wim",
        "\\sources\\boot.wim",
        NULL
    };
    static const char *const default_img_paths[] = {
        "\\LiberNT-ram.img",
        "\\2-libernt\\LiberNT-ram.img",
        "\\libernt\\LiberNT-ram.img",
        NULL
    };
    const char *const *default_paths = ramimg ? default_img_paths : default_wim_paths;
    const char *target_name = ramimg ? "LiberNT-ram.img" : "boot.wim";
    UINT64 block_count = 0;
    UINT32 block_size = 0;
    int read_only;

    if (!probe_lun_ready(dev, &block_count, &block_size, &read_only))
        return 0;

    blkdev_t bdev = {
        .block_count = block_count,
        .block_size = block_size,
        .max_blocks = usb_max_bytes(dev) / block_size,
        .read_blocks = usb_read_blocks,
        .ctx = dev,
    };

    UINT8 *wim_buf = NULL;
    UINT64 wim_size = 0;
    const char *matched = NULL;
    UINT64 t0 = rdtsc();
    EFI_STATUS r = EFI_NOT_FOUND;

    if (wim_path && *wim_path) {
        const char *explicit_paths[2] = { wim_path, NULL };
        r = fatfs_load_wim(&bdev, explicit_paths, &wim_buf, &wim_size, &matched);
    }
    if (EFI_ERROR(r))
        r = fatfs_load_wim(&bdev, default_paths, &wim_buf, &wim_size, &matched);

    if (!EFI_ERROR(r) && wim_buf) {
        UINT64 dt_us = (rdtsc() - t0) / MAX(1ULL, tsc_us(1ULL));
        UINT64 ms = dt_us / 1000ULL;
        UINT64 mb_s = dt_us ? (wim_size / dt_us) : 0;  /* bytes / us == MB/s */
        EFI_STATUS ast = fs_add_file(target_name, wim_buf, wim_size);
        if (EFI_ERROR(ast)) {
            kprintf("usbboot: fs_add_file failed: %s\n", st_str(ast));
            mm_free_pages((EFI_PHYSICAL_ADDRESS)(UINTN)wim_buf, (UINTN)((wim_size + 4095ULL) >> 12));
            return 0;
        }
        kprintf("usbboot: loaded %s (%lu MiB, %lu bytes) in %lu ms (%lu MB/s)\n",
                matched ? matched : target_name, wim_size >> 20, wim_size, ms, mb_s);
        return 1;
    }
    return 0;
}

/* ---- Device enumeration on one root port ---- */

static int address_device(usb_msc_t *dev, int bsr)
{
    xhci_hc_t *hc = dev->hc;
    UINT32 *icc = (UINT32 *)hc->in_ctx;
    UINT32 *sc = (UINT32 *)(hc->in_ctx + hc->ctx_sz);
    UINT32 *ep0 = (UINT32 *)(hc->in_ctx + 2 * hc->ctx_sz);

    memset(hc->in_ctx, 0, 4096);
    icc[1] = (1U << 0) | (1U << 1);
    sc[0] = (1U << 27) | (dev->speed << 20);
    sc[1] = dev->port << 16;

    ep0[1] = (3U << 1) | (4U << 3) | (dev->ep0_mps << 16);
    /* Not the ring's start: with BSR=0 after BSR=1, TRBs have already been used. */
    UINT64 deq = ring_enq_ptr(&dev->ep0);
    ep0[2] = (UINT32)deq;
    ep0[3] = (UINT32)(deq >> 32);
    ep0[4] = 8U;

    UINT32 ctrl = TRB_TYPE(TRB_ADDR_DEV) | (dev->slot_id << 24) | (bsr ? TRB_BSR : 0U);
    return xhci_cmd(hc, hc->in_ctx_phys, ctrl, NULL) == CC_SUCCESS ? 0 : -1;
}

static int update_ep0_mps(usb_msc_t *dev, UINT32 new_mps)
{
    xhci_hc_t *hc = dev->hc;
    UINT32 *icc = (UINT32 *)hc->in_ctx;
    UINT32 *ep0 = (UINT32 *)(hc->in_ctx + 2 * hc->ctx_sz);

    memset(hc->in_ctx, 0, 4096);
    icc[1] = (1U << 1);
    memcpy(ep0, dev->dev_ctx + hc->ctx_sz, hc->ctx_sz);
    ep0[1] = (ep0[1] & 0xFFFFU) | (new_mps << 16);
    dev->ep0_mps = new_mps;

    return xhci_cmd(hc, hc->in_ctx_phys, TRB_TYPE(TRB_EVAL_CTX) | (dev->slot_id << 24), NULL) ==
           CC_SUCCESS ? 0 : -1;
}

static int valid_fs_mps(UINT8 mps)
{
    return mps == 8 || mps == 16 || mps == 32 || mps == 64;
}

/* Reset a port (warm reset for USB 3) and return its new state. */
static UINT32 port_reset(UINT64 psc, UINT32 v)
{
    UINT32 speed = PORTSC_SPEED(v);
    int ss = speed == 0 || speed >= 4;

    wr32(psc, (v & PORTSC_RO_PRESERVE) | (ss ? PORTSC_WPR : PORTSC_PR) | PORTSC_W1C_MASK);
    wait32(psc, PORTSC_PRC, PORTSC_PRC, 500);
    wait32(psc, PORTSC_CCS | PORTSC_PED, PORTSC_CCS | PORTSC_PED, ss ? 500 : 100);
    udelay(20000);
    return rd32(psc);
}

/*
 * Address and configure the device on an enabled port. Returns 1 for mass
 * storage, 0 for another kind of device, -1 on error. Unless it returns 1, the
 * caller disables dev->slot_id.
 */
static int enumerate_msc(xhci_hc_t *hc, UINT32 port, UINT32 speed, int desc_first,
                         usb_msc_t *dev, UINT8 *max_lun_out)
{
    UINT32 slot_id = 0;
    if (xhci_cmd(hc, 0, TRB_TYPE(TRB_ENABLE_SLOT), &slot_id) != CC_SUCCESS)
        return -1;
    if (!slot_id || slot_id > hc->slots_en)
        return xhci_fault(hc, "Enable Slot returned an invalid slot");

    dev->hc = hc;
    dev->slot_id = slot_id;
    dev->port = port;
    dev->speed = speed;
    dev->ep0_mps = speed >= 4 ? 512U : (speed == 3 ? 64U : 8U);

    dev->dev_ctx_phys = dma_alloc_low(hc, 1);
    if (!dev->dev_ctx_phys || ring_init(hc, &dev->ep0) != 0)
        return -1;
    dev->dev_ctx = (UINT8 *)(UINTN)dev->dev_ctx_phys;
    hc->dcbaa[slot_id] = dev->dev_ctx_phys;

    UINT8 ddesc[18];
    UINT32 got = 0;
    if (desc_first) {
        /* For picky USB 2 devices: Default state, GET_DESCRIPTOR(8), then SET_ADDRESS. */
        if (address_device(dev, 1) != 0 ||
            xhci_ctrl_xfer(dev, 0x80, 0x06, 0x0100, 0, ddesc, 8, &got) != 0 || got < 8)
            return -1;
        if (speed == 1 && valid_fs_mps(ddesc[7]))
            dev->ep0_mps = ddesc[7];
    }
    if (address_device(dev, 0) != 0)
        return -1;
    udelay(10000);      /* USB 2.0 9.2.6.3 asks for 2 ms after SET_ADDRESS; slow devices need more */

    if (speed == 1) {
        /* Full-Speed: fetch 8 bytes first to learn true bMaxPacketSize0. */
        if (xhci_ctrl_xfer(dev, 0x80, 0x06, 0x0100, 0, ddesc, 8, &got) != 0 || got < 8)
            return -1;
        if (ddesc[7] != dev->ep0_mps && valid_fs_mps(ddesc[7]) &&
            update_ep0_mps(dev, ddesc[7]) != 0)
            return -1;
    }
    if (xhci_ctrl_xfer(dev, 0x80, 0x06, 0x0100, 0, ddesc, 18, &got) != 0 || got < 18)
        return -1;

    UINT16 vid = le16(ddesc + 8), pid = le16(ddesc + 10);
    UINT8 dcls = ddesc[4];
    BOOT_INFO("usbboot: port %u (speed %u): %04x:%04x class %02x\n", port, speed, vid, pid, dcls);
    if (dcls == 0x09)
        return 0;           /* hub */

    UINT8 cfg_hdr[9];
    if (xhci_ctrl_xfer(dev, 0x80, 0x06, 0x0200, 0, cfg_hdr, 9, &got) != 0 || got < 9)
        return -1;
    UINT16 total = le16(cfg_hdr + 2);
    UINT8 cfg_val = cfg_hdr[5];
    if (total < 9)
        return -1;
    if (total > 4096)
        total = 4096;

    UINT8 *cfg = bs_alloc(total);
    if (!cfg)
        return -1;
    if (xhci_ctrl_xfer(dev, 0x80, 0x06, 0x0200, 0, cfg, total, &got) != 0 || got < 9) {
        efi_free_pool(cfg);
        return -1;
    }
    total = (UINT16)MIN(total, got);

    int in_msc = 0, found_msc = 0;
    UINT8 alt_set = 0;
    for (UINT32 pos = 0; pos + 2 <= total;) {
        UINT8 dlen = cfg[pos], dtype = cfg[pos + 1];
        if (dlen < 2 || pos + dlen > total)
            break;
        if (dtype == 4 && dlen >= 9) {
            if (!found_msc) {
                in_msc = (cfg[pos + 5] == 0x08 && cfg[pos + 6] == 0x06 && cfg[pos + 7] == 0x50);
                if (in_msc) {
                    dev->iface_num = cfg[pos + 2];
                    alt_set = cfg[pos + 3];
                    dev->ep_in_addr = dev->ep_out_addr = 0;
                }
            }
        } else if (dtype == 5 && dlen >= 7 && in_msc && !found_msc) {
            UINT8 addr = cfg[pos + 2];
            UINT8 attr = cfg[pos + 3] & 3U;
            UINT16 mps = le16(cfg + pos + 4) & 0x7FFU;
            UINT8 burst = 0;
            UINT32 nxt = pos + dlen;
            if (nxt + 6 <= total && cfg[nxt] >= 6 && cfg[nxt + 1] == 0x30)
                burst = cfg[nxt + 2];
            if (attr == 2 && mps >= 8) {
                if (addr & 0x80U) {
                    dev->ep_in_addr = addr;
                    dev->ep_in_mps = mps;
                    dev->ep_in_burst = burst;
                    dev->dci_in = 2U * (addr & 0x0FU) + 1U;
                } else {
                    dev->ep_out_addr = addr;
                    dev->ep_out_mps = mps;
                    dev->ep_out_burst = burst;
                    dev->dci_out = 2U * (addr & 0x0FU);
                }
                if (dev->ep_in_addr && dev->ep_out_addr)
                    found_msc = 1;
            }
        }
        pos += dlen;
    }
    efi_free_pool(cfg);

    if (!found_msc)
        return 0;

    if (xhci_ctrl_xfer(dev, 0x00, 0x09, cfg_val, 0, NULL, 0, NULL) != 0)
        return -1;
    if (alt_set && xhci_ctrl_xfer(dev, 0x01, 0x0B, alt_set, dev->iface_num, NULL, 0, NULL) != 0)
        return -1;

    if (ring_init(hc, &dev->in_ring) != 0 || ring_init(hc, &dev->out_ring) != 0 ||
        configure_bulk_eps(dev, 0) != 0)
        return -1;

    UINT8 max_lun = 0;
    int r = xhci_ctrl_xfer(dev, MSC_GET_MAX_LUN_TYPE, MSC_GET_MAX_LUN, 0, dev->iface_num, &max_lun, 1, &got);
    if (dev_gone(dev))
        return -1;
    if (r || got < 1 || max_lun >= MAX_USB_LUNS)
        max_lun = 0;

    *max_lun_out = max_lun;
    return 1;
}

static int probe_port_msc(xhci_hc_t *hc, UINT32 port, usb_msc_t *dev, UINT8 *max_lun_out)
{
    UINT64 psc = hc->op + 0x400 + 0x10ULL * (port - 1);

    for (int tries = 0; tries < ENUM_TRIES && !hc->failed; tries++) {
        UINT32 v = rd32(psc), speed = PORTSC_SPEED(v);

        if (!(v & PORTSC_CCS))
            return 0;
        /* USB 3 ports enable themselves on U0; USB 2 ports need a reset. */
        if (tries || !(v & PORTSC_PED)) {
            if (!tries && speed && speed < 4 && (v & PORTSC_CSC))
                return 0;    /* the connection changed after the debounce check */
            v = port_reset(psc, v);
            if (!(v & PORTSC_CCS) || !(v & PORTSC_PED))
                continue;
        }
        wr32(psc, (v & PORTSC_RO_PRESERVE) | PORTSC_W1C_MASK);

        speed = PORTSC_SPEED(rd32(psc));
        if (speed == 2 || speed == 0)
            return 0;   /* skip Low-Speed or unknown */

        /* A failed Address Device leaves the slot unusable (xHCI 4.6.5): every try takes a new one. */
        UINTN allocs = hc->nallocs;
        memset(dev, 0, sizeof(*dev));
        int r = enumerate_msc(hc, port, speed, tries == 1 && speed < 4, dev, max_lun_out);
        if (r > 0)
            return 1;
        disable_slot(hc, dev->slot_id);
        if (!hc->failed)
            xhci_free_dma(hc, allocs);
        if (!r)
            return 0;
        kprintf("usbboot: %s: root port %u: enumeration attempt %d failed\n", hc->name, port, tries + 1);
    }
    return 0;
}

static int probe_port(xhci_hc_t *hc, UINT32 port, const char *wim_path, int ramimg)
{
    usb_msc_t dev;
    UINT8 max_lun = 0;

    if (!probe_port_msc(hc, port, &dev, &max_lun))
        return 0;

    int loaded = 0;
    for (UINT8 lun = 0; lun <= max_lun && !dev_gone(&dev); lun++) {
        dev.lun = lun;
        if (probe_lun_and_load(&dev, wim_path, ramimg)) {
            loaded = 1;
            break;
        }
    }

    disable_slot(hc, dev.slot_id);
    return loaded;
}

/* ---- EFI_BLOCK_IO_PROTOCOL provider (usbroot persistent USB boot) ---- */

typedef struct __attribute__((packed)) {
    EFI_DEVICE_PATH vendor;
    EFI_GUID guid;
    UINT32 index;
    EFI_DEVICE_PATH end;
} usb_disk_dp_t;
_Static_assert(sizeof(usb_disk_dp_t) == 28, "usb disk device path");

typedef struct {
    EFI_BLOCK_IO_PROTOCOL proto;
    EFI_BLOCK_IO_MEDIA media;
    usb_disk_dp_t dp;
    usb_msc_t *dev;
    UINT8 lun;
} usb_blkio_disk_t;

struct usb_pending_device {
    usb_msc_t dev;
    UINT8 max_lun;
    UINT64 block_count[MAX_USB_LUNS];
    UINT32 block_size[MAX_USB_LUNS];
    BOOLEAN read_only[MAX_USB_LUNS];
    usb_pending_device_t *next;
};

static xhci_hc_t *g_live_hcs[MAX_XHCI_CONTROLLERS];
static UINTN g_live_hc_count;
static UINT32 g_blkio_disk_count;
static int g_usb_shutdown;

static EFI_STATUS EFIAPI blkio_reset(EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN ExtendedVerification)
{
    (void)ExtendedVerification;
    if (!This || !This->Media)
        return EFI_INVALID_PARAMETER;
    usb_blkio_disk_t *d = (usb_blkio_disk_t *)This;
    if (g_usb_shutdown || d->dev->hc->shutdown)
        return EFI_DEVICE_ERROR;
    d->dev->failed = 0;
    (void)bot_fail(d->dev);                 /* sets it again if the reset does not help */
    return dev_gone(d->dev) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
}

static EFI_STATUS blkio_rw(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                           UINTN BufferSize, void *Buffer, int is_write)
{
    if (!This || !This->Media)
        return EFI_INVALID_PARAMETER;
    usb_blkio_disk_t *d = (usb_blkio_disk_t *)This;
    if (g_usb_shutdown || dev_gone(d->dev) || d->dev->hc->shutdown)
        return EFI_DEVICE_ERROR;
    if (!This->Media->MediaPresent)
        return EFI_NO_MEDIA;
    if (MediaId != This->Media->MediaId)
        return EFI_MEDIA_CHANGED;
    if (is_write && This->Media->ReadOnly)
        return EFI_WRITE_PROTECTED;
    if (BufferSize == 0)
        return EFI_SUCCESS;
    if (!Buffer)
        return EFI_INVALID_PARAMETER;

    UINT32 bs = This->Media->BlockSize;
    if (!bs || (BufferSize % bs) != 0)
        return EFI_BAD_BUFFER_SIZE;
    UINT64 count = BufferSize / bs;
    if (Lba > This->Media->LastBlock || count - 1ULL > This->Media->LastBlock - Lba)
        return EFI_INVALID_PARAMETER;

    UINT8 *ptr = Buffer;
    d->dev->lun = d->lun;
    while (count > 0) {
        UINT32 n = (UINT32)MIN(count, 0xFFFFFFFFULL);
        if (usb_rw_blocks(d->dev, bs, Lba, n, ptr, is_write) != 0)
            return EFI_DEVICE_ERROR;
        Lba += n;
        count -= n;
        ptr += (UINTN)n * bs;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI blkio_read_blocks(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                           UINTN BufferSize, void *Buffer)
{
    return blkio_rw(This, MediaId, Lba, BufferSize, Buffer, 0);
}

static EFI_STATUS EFIAPI blkio_write_blocks(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, UINT64 Lba,
                                            UINTN BufferSize, void *Buffer)
{
    return blkio_rw(This, MediaId, Lba, BufferSize, Buffer, 1);
}

static EFI_STATUS EFIAPI blkio_flush_blocks(EFI_BLOCK_IO_PROTOCOL *This)
{
    if (!This || !This->Media)
        return EFI_INVALID_PARAMETER;
    usb_blkio_disk_t *d = (usb_blkio_disk_t *)This;
    if (g_usb_shutdown || dev_gone(d->dev) || d->dev->hc->shutdown)
        return EFI_DEVICE_ERROR;
    d->dev->lun = d->lun;
    return usb_flush_blocks(d->dev) == 0 ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

static int register_blkio_disk(usb_msc_t *dev, UINT8 lun, UINT64 block_count, UINT32 block_size,
                               BOOLEAN read_only)
{
    static const EFI_GUID disk_guid = GUID_PS4_USB_DISK;
    if (!block_count || !block_size || block_size > TRB_MAX_BYTES)
        return 0;
    usb_blkio_disk_t *d = bs_alloc(sizeof(*d));
    if (!d) {
        kprintf("usbboot: out of memory for BlockIo disk #%u\n", g_blkio_disk_count);
        return 0;
    }

    d->media.MediaId = 1;
    d->media.RemovableMedia = 1;
    d->media.MediaPresent = 1;
    d->media.LogicalPartition = 0;
    d->media.ReadOnly = read_only;
    d->media.WriteCaching = 0;
    d->media.BlockSize = block_size;
    d->media.IoAlign = 1;
    d->media.LastBlock = block_count - 1ULL;

    d->proto.Revision = EFI_BLOCK_IO_PROTOCOL_REVISION;
    d->proto.Media = &d->media;
    d->proto.Reset = blkio_reset;
    d->proto.ReadBlocks = blkio_read_blocks;
    d->proto.WriteBlocks = blkio_write_blocks;
    d->proto.FlushBlocks = blkio_flush_blocks;

    d->dp.vendor.Type = DP_HARDWARE;
    d->dp.vendor.SubType = DP_HW_VENDOR;
    d->dp.vendor.Length[0] = (UINT8)(sizeof(EFI_DEVICE_PATH) + sizeof(EFI_GUID) + sizeof(UINT32));
    d->dp.vendor.Length[1] = 0;
    d->dp.guid = disk_guid;
    d->dp.index = g_blkio_disk_count;
    d->dp.end.Type = DP_END;
    d->dp.end.SubType = DP_END_ENTIRE;
    d->dp.end.Length[0] = 4;
    d->dp.end.Length[1] = 0;

    d->dev = dev;
    d->lun = lun;

    EFI_HANDLE h = NULL;
    EFI_STATUS st = g_bs.InstallMultipleProtocolInterfaces(&h, &gBlockIoGuid, &d->proto,
                                                           &gDevicePathGuid, &d->dp.vendor, NULL);
    if (EFI_ERROR(st)) {
        kprintf("usbboot: cannot install BlockIo disk: %s\n", st_str(st));
        efi_free_pool(d);
        return 0;
    }

    BOOT_INFO("usbboot: exposed EFI_BLOCK_IO disk #%u (%lu MiB, %u B/sector)\n",
            g_blkio_disk_count, (block_count * block_size) >> 20, block_size);
    g_blkio_disk_count++;
    return 1;
}

static void expose_port(xhci_hc_t *hc, UINT32 port)
{
    usb_msc_t tmp;
    UINT8 max_lun;

    if (!probe_port_msc(hc, port, &tmp, &max_lun))
        return;
    usb_pending_device_t *pending = bs_alloc(sizeof(*pending));
    if (!pending) {
        kprintf("usbboot: out of memory for %s port %u\n", hc->name, port);
        disable_slot(hc, tmp.slot_id);
        return;
    }
    pending->dev = tmp;
    pending->max_lun = max_lun;
    UINT32 disks = 0;
    for (UINT8 lun = 0; lun <= max_lun && !dev_gone(&pending->dev); lun++) {
        UINT64 block_count;
        UINT32 block_size;
        int read_only;
        pending->dev.lun = lun;
        if (probe_lun_ready(&pending->dev, &block_count, &block_size, &read_only)) {
            pending->block_count[lun] = block_count;
            pending->block_size[lun] = block_size;
            pending->read_only[lun] = read_only;
            disks++;
        }
    }
    if (disks && pending->dev.failed) {     /* a bad LUN must not take the good ones with it */
        pending->dev.failed = 0;
        (void)bot_fail(&pending->dev);
    }
    if (!disks || dev_gone(&pending->dev)) {
        disable_slot(hc, pending->dev.slot_id);
        efi_free_pool(pending);
    } else {
        pending->next = hc->pending;
        hc->pending = pending;
    }
}

static void discard_pending(xhci_hc_t *hc)
{
    usb_pending_device_t *pending = hc->pending;

    hc->pending = NULL;
    while (pending) {
        usb_pending_device_t *next = pending->next;
        efi_free_pool(pending);
        pending = next;
    }
}

static void publish_pending(xhci_hc_t *hc)
{
    usb_pending_device_t **link = &hc->pending;

    if (hc->failed)
        return;
    while (*link) {
        usb_pending_device_t *pending = *link;
        UINT32 installed = 0;

        for (UINT8 lun = 0; lun <= pending->max_lun; lun++)
            if (pending->block_count[lun])
                installed += register_blkio_disk(&pending->dev, lun, pending->block_count[lun],
                                                 pending->block_size[lun], pending->read_only[lun]);
        if (installed) {
            hc->disks += installed;
            link = &pending->next;
        } else {
            *link = pending->next;
            disable_slot(hc, pending->dev.slot_id);
            efi_free_pool(pending);
        }
    }
}

enum port_state { PORT_IDLE, PORT_PENDING, PORT_READY };

static enum port_state port_state(UINT32 v, UINT64 now, UINT64 *attached, int expired)
{
    UINT32 speed = PORTSC_SPEED(v), link = PORTSC_PLS(v);

    if (v == 0xFFFFFFFFU)
        return PORT_IDLE;
    if (!(v & PORTSC_CCS)) {
        *attached = 0;
        return !expired && (link == PLS_POLLING || link == PLS_RECOVERY) ? PORT_PENDING : PORT_IDLE;
    }
    if (speed == 2)                         /* Low-Speed cannot be Mass Storage */
        return PORT_IDLE;
    if (v & PORTSC_PED)
        return PORT_READY;
    if (speed == 1 || speed == 3) {
        /* USB 2.0 needs a stable connection before issuing Port Reset. */
        if (!*attached || (v & PORTSC_CSC)) {
            if (expired) {
                *attached = 0;
                return PORT_IDLE;
            }
            *attached = now;
        }
        return now - *attached >= tsc_us(100000) ? PORT_READY : PORT_PENDING;
    }
    return expired ? PORT_READY : PORT_PENDING; /* allow the warm-reset fallback */
}

static UINT64 disk_ports(const xhci_hc_t *hc, int failed_too)
{
    UINT64 ports = 0;

    for (const usb_pending_device_t *p = hc->pending; p; p = p->next)
        if (failed_too || !p->dev.failed)
            ports |= 1ULL << (p->dev.port - 1);
    return ports;
}

/* A warm entry need not wait for more ports once every port that had a disk in the
 * previous boot has one again: the disk it booted from is among them. */
static int known_disks_ready(xhci_hc_t *const *hcs, UINTN active)
{
    int known = 0;

    for (UINTN i = 0; i < MAX_XHCI_CONTROLLERS; i++) {
        UINT64 want = warmboot_usb_disks(i), have = 0;
        if (!want)
            continue;
        for (UINTN j = 0; j < active; j++)
            if (hcs[j]->index == i && !hcs[j]->failed)
                have = disk_ports(hcs[j], 0);
        if ((have & want) != want)
            return 0;
        known = 1;
    }
    return known;
}

static EFI_STATUS usbboot_scan(const char *wim_path, int ramimg, int expose)
{
    const xhci_ctrl_t *list;
    UINTN n = usb_xhci_list(&list), active = 0;
    xhci_hc_t *hcs[MAX_XHCI_CONTROLLERS] = { 0 };
    const char *label = expose ? "persistent USB disks (usbroot)" :
                        wim_path && *wim_path ? wim_path : ramimg ? "LiberNT-ram.img" : "boot.wim";
    EFI_STATUS result = EFI_NOT_FOUND;

    if (!n)
        return EFI_NOT_FOUND;
    BOOT_INFO("usbboot: scanning %lu xHCI controller%s for %s...\n", n, n == 1 ? "" : "s", label);

    for (UINTN i = 0; i < n; i++) {
        xhci_hc_t *hc = bs_alloc(sizeof(*hc));
        if (!hc) {
            kprintf("usbboot: out of memory for %s\n", list[i].name);
            continue;
        }
        EFI_STATUS st = xhci_init(hc, list[i].name, list[i].base);
        if (EFI_ERROR(st)) {
            kprintf("usbboot: %s init failed: %s\n", list[i].name, st_str(st));
            if (st == EFI_DEVICE_ERROR) {
                result = st;       /* controller state or DMA ownership is unsafe */
                goto done;
            }
            efi_free_pool(hc);
            continue;
        }
        hc->index = i;
        hcs[active++] = hc;
        DBG("usbboot: %s (%u ports, CSZ=%u, sp=%u)\n", hc->name, hc->max_ports, hc->csz, hc->sp_cnt);
    }

    /* Finish observing usbroot ports before enumeration: one slow disk must
     * not block detection of another. Only an observed USB2 attach can extend
     * the deadline, for the remainder of its debounce interval. */
    UINT64 start = rdtsc(), limit = tsc_us(g_ps4_sb ? 700000 : 150000);
    while (active) {
        UINT64 now = rdtsc(), ready[MAX_XHCI_CONTROLLERS] = { 0 };
        int expired = now - start >= limit, pending = 0;
        for (UINTN i = 0; i < active; i++) {
            xhci_hc_t *hc = hcs[i];
            if (hc->failed)
                continue;
            for (UINT32 p = 0; p < hc->max_ports; p++) {
                UINT64 bit = 1ULL << p, psc = hc->op + 0x400 + 0x10ULL * p;
                if (hc->probed_ports & bit)
                    continue;
                UINT32 v = rd32(psc);
                enum port_state state = port_state(v, now, &hc->connected_at[p], expired);
                if (state == PORT_PENDING) {
                    if (v & PORTSC_CSC)
                        wr32(psc, (v & PORTSC_RO_PRESERVE) | PORTSC_CSC);
                    pending = 1;
                } else if (state == PORT_READY)
                    ready[i] |= bit;
            }
        }
        for (UINTN i = 0; i < active; i++) {
            xhci_hc_t *hc = hcs[i];
            for (UINT32 p = 0; ready[i] && !hc->failed; ready[i] >>= 1, p++) {
                if (!(ready[i] & 1))
                    continue;
                hc->probed_ports |= 1ULL << p;
                if (expose)
                    expose_port(hc, p + 1);
                else if (probe_port(hc, p + 1, wim_path, ramimg)) {
                    result = EFI_SUCCESS;
                    goto done;
                }
            }
        }
        if ((expired && !pending) || (expose && known_disks_ready(hcs, active)))
            break;
        udelay(1000);
    }

done:
    if (expose)
        for (UINTN i = 0; i < active; i++) {
            publish_pending(hcs[i]);
            warmboot_save_usb_disks(hcs[i]->index, disk_ports(hcs[i], 1));
        }
    for (UINTN i = 0; i < active; i++) {
        xhci_hc_t *hc = hcs[i];
        if (hc->disks && !hc->failed) {
            g_live_hcs[g_live_hc_count++] = hc;
            DBG("usbboot: %s active (%u BlockIo disks; will HCRST at ExitBootServices)\n", hc->name, hc->disks);
            if (result == EFI_NOT_FOUND)
                result = EFI_SUCCESS;
        } else if (EFI_ERROR(xhci_teardown(hc))) {
            discard_pending(hc);
            result = EFI_DEVICE_ERROR;
        } else {
            DBG("usbboot: %s reset cleanly\n", hc->name);
            discard_pending(hc);
            if (!hc->disks)
                efi_free_pool(hc);
        }
    }
    if (result == EFI_NOT_FOUND)
        kprintf("usbboot: %s not found on USB storage\n", label);
    return result;
}

EFI_STATUS usbboot_expose_block_io(void)
{
    if (g_live_hc_count)
        return EFI_SUCCESS;
    return usbboot_scan(NULL, 0, 1);
}

EFI_STATUS usbboot_shutdown(void)
{
    EFI_STATUS result = EFI_SUCCESS;

    for (UINTN i = 0; i < g_live_hc_count; i++) {
        xhci_hc_t *hc = g_live_hcs[i];
        if (!hc)
            continue;
        /* No allocations or frees: the caller already took the memory map. */
        if (EFI_ERROR(usb_xhci_reset(hc->name, hc->op))) {
            hc->failed = 1;
            result = EFI_DEVICE_ERROR;
        } else {
            hc->shutdown = 1;
            g_live_hcs[i] = NULL;
            kprintf("usbboot: %s HCRST clean at ExitBootServices\n", hc->name);
        }
    }
    if (!EFI_ERROR(result)) {
        g_usb_shutdown = 1;
        g_live_hc_count = 0;
    }
    return result;
}

EFI_STATUS usbboot_load_image(const char *wim_path, int ramimg)
{
    return usbboot_scan(wim_path, ramimg, 0);
}

EFI_STATUS usbboot_load_wim(const char *wim_path)
{
    return usbboot_load_image(wim_path, 0);
}
