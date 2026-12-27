/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "shim.h"

enum reset_fault { RESET_OK, STUCK_RUNNING, STUCK_HCRST, STUCK_CNR };
static struct {
    UINT32 cmd, sts, resets;
    enum reset_fault fault;
} controllers[2];
static UINTN freed, doorbells;
static UINT64 now;

UINT32 g_ps4_sb;
UINT64 g_uc_alias;

static UINT64 previous_disks[MAX_XHCI_CONTROLLERS];
UINT64 warmboot_usb_disks(UINTN controller) { return previous_disks[controller]; }
void warmboot_save_usb_disks(UINTN controller, UINT64 ports) { previous_disks[controller] = ports; }

static UINT32 sim_read(UINT64 addr);
static void sim_write(UINT64 addr, UINT32 value);

static UINT32 read_reg(UINT64 addr)
{
    if (addr >= 0x10000)
        return sim_read(addr);
    UINTN i = (addr >> 12) - 1;
    return (addr & 4) ? controllers[i].sts : controllers[i].cmd;
}

static void write_reg(UINT64 addr, UINT32 value)
{
    if (addr >= 0x10000) {
        sim_write(addr, value);
        return;
    }
    UINTN i = (addr >> 12) - 1;
    if (addr >= 0x1100 && addr < 0x1200)
        doorbells++;
    if (addr & 0xFFF)
        return;
    controllers[i].cmd = value;
    if (value & 2) {
        CHECK_EQ(controllers[i].sts & 1, 1);
        controllers[i].resets++;
        if (controllers[i].fault != STUCK_HCRST)
            controllers[i].cmd = 0;
        if (controllers[i].fault == STUCK_CNR)
            controllers[i].sts |= 1U << 11;
    } else if (!(value & 1) && controllers[i].fault != STUCK_RUNNING) {
        controllers[i].sts |= 1;
    }
}

static UINT64 ticks(void) { return now += 10000; }
static UINT64 micros_to_ticks(UINT64 us) { return us; }

#define mmio_read32 read_reg
#define mmio_write32 write_reg
#define rdtsc ticks
#define tsc_us micros_to_ticks
#include "usbboot.c"
#undef mmio_read32
#undef mmio_write32
#undef rdtsc
#undef tsc_us

EFI_STATUS mm_free_pages(EFI_PHYSICAL_ADDRESS addr, UINTN pages)
{
    if (addr != 0x4000)
        return munmap((void *)addr, pages * EFI_PAGE_SIZE) ? EFI_NOT_FOUND : EFI_SUCCESS;
    CHECK_EQ(pages, 1);
    freed++;
    return EFI_SUCCESS;
}

/*
 * A small xHCI controller at SIM_BASE with one mass storage device on port 1.
 * DMA addresses are host pointers. Commands and TDs run inside the doorbell write.
 */
#define SIM_BASE     0x10000ULL
#define SIM_OP       (SIM_BASE + 0x40)
#define SIM_DB       (SIM_BASE + 0x1000)
#define SIM_RT       (SIM_BASE + 0x2000)
#define SIM_PORTSC   (SIM_OP + 0x400)
#define SIM_BLOCKS   8192U
#define SIM_DCI_OUT  2U
#define SIM_DCI_IN   3U

typedef struct { xhci_trb_t *deq; UINT32 cycle; int pending; } sim_ep_t;

static struct {
    UINT32 cmd, sts, crcr, portsc, speed;
    UINT64 dcbaa, erst, er_base;
    UINT32 er_enq, er_cycle;
    sim_ep_t cr, ep[4];
    UINT32 slot, slots_used, slot_state, desc_read, port_resets;    /* 0 Enabled, 1 Default, 2 Addressed, 3 broken */
    /* device */
    UINT8 disk[SIM_BLOCKS * 512], sense[18];
    bot_cbw_t cbw;
    UINT32 phase, tag_resets, toggle[4], host_toggle[4];
    UINT32 cmd_count[64], scsi_count[256], max_xfer;
    /* faults: number of times each is still to happen */
    UINT32 hang_cmd, hang_cmds, no_abort, no_disable, no_max_lun, old_hci, hang_ep, hang_xfers, stall_data, check_cond, bad_eps;
    UINT32 short_by;
    UINT32 needs_start, no_medium, fail_addr, needs_desc;
    UINT64 ready_at;
} sim;

static UINT32 *sim_ctx(UINT32 dci)
{
    return (UINT32 *)(UINTN)(((UINT64 *)(UINTN)sim.dcbaa)[sim.slot] + dci * 32U);
}

static void sim_event(UINT64 param, UINT32 cc, UINT32 residual, UINT32 ctrl)
{
    xhci_trb_t *e = (xhci_trb_t *)(UINTN)sim.er_base + sim.er_enq;
    *e = (xhci_trb_t){ param, (cc << 24) | residual, ctrl | sim.er_cycle };
    if (++sim.er_enq == ER_TRBS) {
        sim.er_enq = 0;
        sim.er_cycle ^= 1U;
    }
}

/* Step to the next TRB the software has handed over; follows Link TRBs. */
static xhci_trb_t *sim_peek(sim_ep_t *r, UINT32 chained)
{
    if ((r->deq->ctrl & 1U) != r->cycle)
        return NULL;
    if (((r->deq->ctrl >> 10) & 0x3FU) == TRB_LINK) {
        CHECK_EQ((r->deq->ctrl >> 4) & 1U, chained);
        r->cycle ^= (r->deq->ctrl >> 1) & 1U;
        r->deq = (xhci_trb_t *)(UINTN)r->deq->param;
        if ((r->deq->ctrl & 1U) != r->cycle)
            return NULL;
    }
    return r->deq;
}

static void sim_set_ep(UINT32 dci, UINT64 deq)
{
    sim.ep[dci] = (sim_ep_t){ .deq = (xhci_trb_t *)(UINTN)(deq & ~0xFULL), .cycle = deq & 1U };
}

static void sim_abort(void)
{
    if (sim.no_abort)
        return;
    if (sim.cr.pending) {
        sim_event((UINTN)sim.cr.deq, CC_CMD_ABORTED, 0, TRB_TYPE(TRB_EV_CMD));
        sim.cr.deq++;
        sim.cr.pending = 0;
    }
    sim_event((UINTN)sim.cr.deq, CC_RING_STOPPED, 0, TRB_TYPE(TRB_EV_CMD));
    sim.crcr &= ~CRCR_CRR;
}

static UINT32 sim_command(const xhci_trb_t *t, UINT32 type)
{
    const UINT32 *in = (const UINT32 *)(UINTN)t->param;
    UINT32 dci = (t->ctrl >> 16) & 0x1FU;

    if (type == TRB_CMD_NOOP)
        return CC_SUCCESS;
    if (type == TRB_ENABLE_SLOT) {
        CHECK_EQ(sim.slot, 0);
        sim.slot = ++sim.slots_used;
        sim.slot_state = sim.desc_read = 0;
        return CC_SUCCESS;
    }
    CHECK_EQ(t->ctrl >> 24, sim.slot);
    UINT32 *ctx = type == TRB_DISABLE_SLOT ? NULL : sim_ctx(dci);
    switch (type) {
    case TRB_DISABLE_SLOT:
        if (sim.no_disable)
            return CC_CTX_STATE;
        sim.slot = 0;
        return CC_SUCCESS;
    case TRB_ADDR_DEV:
        if (sim.slot_state >= ((t->ctrl & TRB_BSR) ? 1U : 2U))
            return CC_CTX_STATE;
        memcpy(sim_ctx(0), in + 8, 64);
        sim_ctx(1)[0] = EP_RUNNING;
        sim_set_ep(1, *(const UINT64 *)(in + 16 + 2));
        sim.slot_state = (t->ctrl & TRB_BSR) ? 1 : 2;
        if (sim.slot_state == 2 && (sim.fail_addr || (sim.needs_desc && !sim.desc_read))) {
            if (sim.fail_addr)
                sim.fail_addr--;
            sim.slot_state = 3;
            return 4;       /* USB Transaction Error */
        }
        return CC_SUCCESS;
    case TRB_EVAL_CTX:
        CHECK_EQ(in[1], 2);
        sim_ctx(1)[1] = in[16 + 1];
        return CC_SUCCESS;
    case TRB_CONFIG_EP:
        for (dci = SIM_DCI_OUT; dci <= SIM_DCI_IN; dci++) {
            CHECK((in[1] >> dci) & 1U);
            if ((in[0] >> dci) & 1U)
                CHECK((sim_ctx(dci)[0] & 7U) == EP_STOPPED);
            memcpy(sim_ctx(dci), in + 8 * (dci + 1), 32);
            sim_ctx(dci)[0] = EP_RUNNING;
            sim_set_ep(dci, *(const UINT64 *)(in + 8 * (dci + 1) + 2));
            sim.host_toggle[dci] = 0;
        }
        return CC_SUCCESS;
    case TRB_STOP_EP:
        if ((ctx[0] & 7U) != EP_RUNNING)
            return CC_CTX_STATE;
        if (sim.bad_eps)
            return 5;
        if (sim.ep[dci].pending)
            sim_event((UINTN)sim.ep[dci].deq, 26, 0, TRB_TYPE(TRB_EV_XFER) | (sim.slot << 24) | (dci << 16));
        ctx[0] = EP_STOPPED;
        return CC_SUCCESS;
    case TRB_RESET_EP:
        if ((ctx[0] & 7U) != EP_HALTED)
            return CC_CTX_STATE;
        ctx[0] = EP_STOPPED;
        sim.host_toggle[dci] = 0;
        return CC_SUCCESS;
    case TRB_SET_DEQ:
        if ((ctx[0] & 7U) != EP_STOPPED)
            return CC_CTX_STATE;
        sim_set_ep(dci, t->param);
        return CC_SUCCESS;
    }
    return 5; /* TRB Error */
}

static void sim_commands(void)
{
    xhci_trb_t *t;

    sim.crcr |= CRCR_CRR;
    while (!sim.cr.pending && (t = sim_peek(&sim.cr, 0)) != NULL) {
        UINT32 type = (t->ctrl >> 10) & 0x3FU;
        sim.cmd_count[type]++;
        if (type == sim.hang_cmd && sim.hang_cmds) {
            sim.hang_cmds--;
            sim.cr.pending = 1;
            return;
        }
        UINT32 slot = sim.slot, cc = sim_command(t, type);
        sim.cr.deq++;
        sim_event((UINTN)t, cc, 0, TRB_TYPE(TRB_EV_CMD) | ((slot ? slot : sim.slot) << 24));
    }
}

/* Answer one control request; returns the number of data bytes. */
static UINT32 sim_control(UINT64 setup, UINT8 *out)
{
    static const UINT8 dev_desc[18] = { 18, 1, 0, 2, 0, 0, 0, 64, 0x34, 0x12, 0x78, 0x56 };
    static const UINT8 cfg_desc[32] = {
        9, 2, 32, 0, 1, 1, 0, 0x80, 50,  9, 4, 0, 0, 2, 8, 6, 0x50, 0,
        7, 5, 0x81, 2, 0, 2, 0,          7, 5, 0x01, 2, 0, 2, 0
    };
    UINT32 len = (UINT32)(setup >> 48), n = 0;
    const UINT8 *src = NULL;

    switch (setup & 0xFFFFFFFFU) {
    case 0x01000680: sim.desc_read = 1; src = dev_desc; n = sizeof(dev_desc); break;
    case 0x02000680: src = cfg_desc; n = sizeof(cfg_desc); break;
    case 0x0000FEA1: out[0] = 0; return 1;
    case 0x0000FF21: sim.phase = 0; sim.tag_resets++; break;
    case 0x00000102:
        sim.toggle[(setup >> 32) & 0x80U ? SIM_DCI_IN : SIM_DCI_OUT] = 0;
        break;
    }
    n = MIN(n, len);
    if (n)
        memcpy(out, src, n);
    return n;
}

/* Run the device side of one bulk TD held in a flat buffer; returns the bytes moved or -1 (STALL). */
static int sim_bulk(UINT32 dci, UINT8 *buf, UINT32 len)
{
    /* The device drops packets whose toggle repeats, so both ends must agree. */
    CHECK_EQ(sim.toggle[dci], sim.host_toggle[dci]);
    sim.toggle[dci]++;
    sim.host_toggle[dci]++;
    if (sim.phase == 0) {
        CHECK_EQ(dci, SIM_DCI_OUT);
        CHECK_EQ(len, sizeof(sim.cbw));
        memcpy(&sim.cbw, buf, sizeof(sim.cbw));
        sim.scsi_count[sim.cbw.cb[0]]++;
        sim.max_xfer = MAX(sim.max_xfer, sim.cbw.xfer_len);
        sim.phase = sim.cbw.xfer_len ? 1 : 2;
        return (int)len;
    }
    if (sim.phase == 1) {
        UINT8 op = sim.cbw.cb[0];
        UINT8 *at = sim.disk + (op == 0x28 || op == 0x2A ? (UINTN)be32(sim.cbw.cb + 2) * 512U : 0);
        sim.phase = 2;
        if (sim.stall_data) {
            sim.stall_data--;
            return -1;
        }
        if (dci == SIM_DCI_IN)
            memset(buf, 0, len);
        if (op == 0x2A)
            memcpy(at, buf, len);
        else if (op == 0x28)
            memcpy(buf, at, len -= MIN(len, sim.short_by));
        else if (op == 0x03)
            memcpy(buf, sim.sense, len);
        else if (op == 0x25)
            memcpy(buf, (const UINT8[8]){ 0, 0, (SIM_BLOCKS - 1) >> 8, (UINT8)(SIM_BLOCKS - 1), 0, 0, 2, 0 }, 8);
        return (int)len;
    }
    bot_csw_t csw = { 0x53425355U, sim.cbw.tag, sim.short_by, 0 };
    CHECK_EQ(dci, SIM_DCI_IN);
    sim.phase = 0;
    sim.short_by = 0;
    if (sim.check_cond && sim.cbw.cb[0] != 0x03) {
        sim.check_cond--;
        csw.status = 1;
    }
    if (sim.cbw.cb[0] == 0x1B) {
        CHECK_EQ(sim.cbw.cb[4], 1);
        if (sim.needs_start)
            sim.ready_at = now + 8000000;
        sim.needs_start = 0;
    }
    if (sim.cbw.cb[0] == 0x00 && (sim.no_medium || sim.needs_start || now < sim.ready_at)) {
        csw.status = 1;
        sim.sense[2] = 0x02;
        sim.sense[12] = sim.no_medium ? 0x3A : 0x04;
        sim.sense[13] = sim.no_medium ? 0 : sim.needs_start ? 2 : 1;
    }
    memcpy(buf, &csw, sizeof(csw));
    return sizeof(csw);
}

static void sim_transfer(UINT32 dci)
{
    static UINT8 flat[2U << 20];
    UINT32 ev = TRB_TYPE(TRB_EV_XFER) | (sim.slot << 24) | (dci << 16);
    UINT32 *ctx = sim_ctx(dci);
    sim_ep_t *ep = &sim.ep[dci];
    xhci_trb_t *t;

    if ((ctx[0] & 7U) == EP_STOPPED)
        ctx[0] = EP_RUNNING;
    CHECK_EQ(ctx[0] & 7U, EP_RUNNING);
    while ((t = sim_peek(ep, 0)) != NULL) {
        if (dci == sim.hang_ep && sim.hang_xfers) {
            sim.hang_xfers--;
            ep->pending = 1;
            return;
        }
        if (dci == 1) {
            UINT32 type = (t->ctrl >> 10) & 0x3FU;
            static UINT32 got;
            if (type == TRB_SETUP) {
                if (sim.no_max_lun && (UINT16)t->param == 0xFEA1) {
                    ctx[0] = EP_HALTED;
                    sim_event((UINTN)t, CC_STALL, 0, ev);
                    return;
                }
                got = sim_control(t->param, flat);
            } else if (type == TRB_DATA) {
                UINT32 n = MIN(got, t->status);
                memcpy((void *)(UINTN)t->param, flat, n);
                if (n < t->status)
                    sim_event((UINTN)t, CC_SHORT_PKT, t->status - n, ev);
            } else {
                sim_event((UINTN)t, CC_SUCCESS, 0, ev);
            }
            ep->deq++;
            continue;
        }
        /* Collect the whole TD, then let the device answer. */
        xhci_trb_t *td[64];
        UINT32 n = 0, total = 0, chained;
        do {
            t = sim_peek(ep, n != 0);
            CHECK(t != NULL && n < 64);
            if (!t || n >= 64)
                return;
            UINT32 len = t->status & 0x1FFFFU;
            CHECK(len <= 65536U && (t->param >> 16) == ((t->param + len - 1) >> 16));
            CHECK_EQ((t->ctrl >> 10) & 0x3FU, TRB_NORMAL);
            if (dci == SIM_DCI_OUT)
                memcpy(flat + total, (void *)(UINTN)t->param, len);
            total += len;
            chained = (t->ctrl >> 4) & 1U;
            CHECK_EQ((t->ctrl >> 5) & 1U, !chained);
            CHECK_EQ((t->ctrl >> 2) & 1U, dci == SIM_DCI_IN);
            if (!chained)
                CHECK_EQ((t->status >> 17) & 0x1FU, 0);
            td[n++] = t;
            ep->deq++;
        } while (chained);
        int moved = sim_bulk(dci, flat, total);
        if (moved < 0) {
            ctx[0] = EP_HALTED;
            sim_event((UINTN)td[0], CC_STALL, td[0]->status & 0x1FFFFU, ev);
            return;
        }
        for (UINT32 i = 0, at = 0; i < n; i++) {
            UINT32 len = td[i]->status & 0x1FFFFU, part = MIN(len, (UINT32)moved - at);
            if (dci == SIM_DCI_IN)
                memcpy((void *)(UINTN)td[i]->param, flat + at, part);
            at += part;
            if (part < len) {
                /* xHCI 4.10.1.1.2: one event where the packet was short, one for the IOC TRB. */
                sim_event((UINTN)td[i], CC_SHORT_PKT, len - part, ev);
                if (i < n - 1)
                    sim_event((UINTN)td[n - 1], CC_SUCCESS, td[n - 1]->status & 0x1FFFFU, ev);
                break;
            }
            if (i == n - 1)
                sim_event((UINTN)td[i], CC_SUCCESS, 0, ev);
        }
    }
}

static UINT32 sim_read(UINT64 a)
{
    switch (a) {
    case SIM_BASE:        return (sim.old_hci ? 0x00960000U : 0x01000000U) | 0x40U;
    case SIM_BASE + 4:    return (1U << 24) | 32U;
    case SIM_BASE + 0x14: return SIM_DB - SIM_BASE;
    case SIM_BASE + 0x18: return SIM_RT - SIM_BASE;
    case SIM_OP:          return sim.cmd;
    case SIM_OP + 4:      return sim.sts;
    case SIM_OP + 0x18:   return sim.crcr & CRCR_CRR;
    case SIM_PORTSC:      return sim.portsc | (sim.speed << 10);
    }
    return 0;
}

static void sim_write(UINT64 a, UINT32 v)
{
    if (a >= SIM_DB && a < SIM_DB + 0x400) {
        if (a == SIM_DB)
            sim_commands();
        else if ((a - SIM_DB) / 4 == sim.slot)
            sim_transfer(v);
        return;
    }
    switch (a) {
    case SIM_OP:
        sim.cmd = v & ~USBCMD_HCRST;
        sim.sts = (v & USBCMD_RUN) ? 0 : USBSTS_HALTED;
        break;
    case SIM_OP + 0x18:
        if ((v & CRCR_CA) && (sim.crcr & CRCR_CRR))
            sim_abort();
        else if (!(sim.crcr & CRCR_CRR))
            sim.cr = (sim_ep_t){ .deq = (xhci_trb_t *)(UINTN)(v & ~0x3FU), .cycle = v & 1U };
        break;
    case SIM_OP + 0x30:
        sim.dcbaa = v;
        break;
    case SIM_RT + 0x30:
        sim.er_base = v ? ((xhci_erst_t *)(UINTN)v)->base : 0;
        sim.er_cycle = 1;
        break;
    case SIM_PORTSC:
        CHECK(!(v & PORTSC_PED));
        if (v & (PORTSC_PR | PORTSC_WPR)) {
            CHECK_EQ(sim.slot, 0);
            CHECK_EQ(!!(v & PORTSC_WPR), sim.speed >= 4);
            sim.port_resets++;
            sim.portsc |= PORTSC_PED | PORTSC_PRC;
        } else
            sim.portsc &= ~(v & PORTSC_W1C_MASK);
        break;
    }
}

static void test_data_completion(void)
{
    const UINT8 bounce[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    UINT8 data[8] = { 0 };
    UINT32 actual;
    bot_csw_t csw = { 0 };

    CHECK(bot_finish_data(&csw, 8, 7, bounce, data, NULL) != 0);
    csw.residue = 2;
    CHECK(bot_finish_data(&csw, 8, 8, bounce, data, NULL) != 0);
    CHECK(bot_finish_data(&csw, 8, 8, bounce, NULL, NULL) != 0);
    CHECK_EQ(data[0], 0);
    CHECK_EQ(bot_finish_data(&csw, 8, 7, bounce, data, &actual), 0);
    CHECK_EQ(actual, 6);
    CHECK(!memcmp(data, bounce, 6));
    CHECK_EQ(data[6], 0);
    csw.residue = 0;
    CHECK_EQ(bot_finish_data(&csw, 8, 8, bounce, data, NULL), 0);
    CHECK(!memcmp(data, bounce, sizeof(data)));
}

static void test_dma_handoff(void)
{
    xhci_hc_t hc = { .name = "hc0", .op = 0x1000, .nallocs = 1, .allocs = {{ 0x4000, 1 }} };

    for (enum reset_fault fault = STUCK_RUNNING; fault <= STUCK_CNR; fault++) {
        controllers[0].cmd = 1;
        controllers[0].sts = 0;
        controllers[0].resets = 0;
        controllers[0].fault = fault;
        CHECK_ST(xhci_teardown(&hc), EFI_DEVICE_ERROR);
        CHECK_EQ(controllers[0].resets, fault == STUCK_RUNNING ? 0 : 1);
        CHECK_EQ(freed, 0);
    }
    controllers[0].fault = RESET_OK;
    controllers[0].sts = 1;
    CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
    CHECK_EQ(freed, 1);

    xhci_hc_t second = { .name = "hc1", .op = 0x2000, .nallocs = 1 };
    controllers[0].cmd = controllers[1].cmd = 1;
    controllers[0].sts = controllers[1].sts = 0;
    controllers[0].fault = STUCK_RUNNING;
    g_live_hcs[0] = &hc;
    g_live_hcs[1] = &second;
    g_live_hc_count = 2;
    unit_log_reset();
    CHECK_ST(usbboot_shutdown(), EFI_DEVICE_ERROR);
    CHECK(strstr(unit_log, "hc0 HCRST clean") == NULL);
    CHECK(strstr(unit_log, "hc1 HCRST clean") != NULL);
    controllers[0].fault = RESET_OK;
    controllers[0].sts = 1;
    CHECK_ST(usbboot_shutdown(), EFI_SUCCESS);
    CHECK_EQ(controllers[1].resets, 1);   /* retry only the controller that failed */
    CHECK_EQ(freed, 1);                   /* ExitBootServices must not change the map */
}

static void test_port_readiness(void)
{
    UINT64 attached = 0;
    UINT32 high_speed = (3U << 10) | PORTSC_CCS;
    UINT32 super_speed = (4U << 10) | PORTSC_CCS;

    CHECK_EQ(port_state(super_speed | PORTSC_PED, 1000, &attached, 0), PORT_READY);
    CHECK_EQ(port_state(super_speed, 1000, &attached, 0), PORT_PENDING);
    CHECK_EQ(port_state(super_speed, 700000, &attached, 1), PORT_READY);
    CHECK_EQ(port_state(high_speed | PORTSC_CSC, 1000, &attached, 0), PORT_PENDING);
    CHECK_EQ(port_state(high_speed, 100000, &attached, 0), PORT_PENDING);
    CHECK_EQ(port_state(0, 101000, &attached, 0), PORT_IDLE);
    CHECK_EQ(port_state(high_speed, 102000, &attached, 0), PORT_PENDING);
    CHECK_EQ(port_state(high_speed, 202000, &attached, 0), PORT_READY);

    attached = 0;
    CHECK_EQ(port_state(high_speed | PORTSC_CSC, 138000, &attached, 0), PORT_PENDING);
    CHECK_EQ(port_state(high_speed, 150000, &attached, 1), PORT_PENDING);
    CHECK_EQ(port_state(high_speed, 237999, &attached, 1), PORT_PENDING);
    CHECK_EQ(port_state(high_speed, 238000, &attached, 1), PORT_READY);
    CHECK_EQ(port_state(high_speed | PORTSC_CSC, 238001, &attached, 1), PORT_IDLE);
    CHECK_EQ(port_state(high_speed, 238002, &attached, 1), PORT_IDLE);
    CHECK_EQ(port_state(PLS_POLLING << 5, 238002, &attached, 1), PORT_IDLE);
}

static void test_pending_block_io(void)
{
    xhci_hc_t hc = { .failed = 1 };
    usb_pending_device_t *pending = bs_alloc(sizeof(*pending));
    UINTN count = 0;
    EFI_HANDLE *handles = NULL;
    EFI_BLOCK_IO_PROTOCOL *blk = NULL;
    UINT8 sector[512] = { 0 };

    g_usb_shutdown = 0;
    CHECK(pending != NULL);
    pending->max_lun = 1;
    pending->block_count[0] = 16;
    pending->block_size[0] = sizeof(sector);
    pending->read_only[0] = 1;
    hc.pending = pending;
    publish_pending(&hc);
    CHECK_EQ(hc.disks, 0);
    CHECK_ST(g_bs.LocateHandleBuffer(ByProtocol, (EFI_GUID *)&gBlockIoGuid, NULL, &count, &handles),
             EFI_NOT_FOUND);
    discard_pending(&hc);

    hc.failed = 0;
    pending = bs_alloc(sizeof(*pending));
    CHECK(pending != NULL);
    pending->max_lun = 1;
    pending->block_count[0] = 16;
    pending->block_size[0] = sizeof(sector);
    pending->read_only[0] = 1;
    pending->dev.hc = &hc;
    pending->dev.slot_id = 1;
    hc.pending = pending;
    publish_pending(&hc);
    CHECK_EQ(hc.disks, 1);
    CHECK_ST(g_bs.LocateHandleBuffer(ByProtocol, (EFI_GUID *)&gBlockIoGuid, NULL, &count, &handles),
             EFI_SUCCESS);
    CHECK_EQ(count, 1);
    CHECK_ST(g_bs.HandleProtocol(handles[0], (EFI_GUID *)&gBlockIoGuid, (void **)&blk), EFI_SUCCESS);
    CHECK_EQ(blk->Media->ReadOnly, 1);
    CHECK_ST(blkio_rw(blk, blk->Media->MediaId, 0, sizeof(sector), sector, 1), EFI_WRITE_PROTECTED);
    CHECK_ST(g_bs.UninstallMultipleProtocolInterfaces(handles[0], (EFI_GUID *)&gBlockIoGuid, blk,
                                                      (EFI_GUID *)&gDevicePathGuid,
                                                      &((usb_blkio_disk_t *)blk)->dp.vendor, NULL),
             EFI_SUCCESS);
    CHECK_ST(efi_free_pool((usb_blkio_disk_t *)blk), EFI_SUCCESS);
    efi_free_pool(handles);
    discard_pending(&hc);
}

static void test_known_disks(void)
{
    usb_pending_device_t boot = { .dev.port = 3 }, data = { .dev.port = 1 }, added = { .dev.port = 2 };
    xhci_hc_t first = { .index = 0 }, second = { .index = 2 };
    xhci_hc_t *hcs[] = { &first, &second };

    CHECK(!known_disks_ready(hcs, 2));          /* cold boot: nothing is known */
    previous_disks[0] = 1U << 0;
    previous_disks[2] = 1U << 2;
    CHECK(!known_disks_ready(hcs, 2));
    first.pending = &data;
    CHECK(!known_disks_ready(hcs, 2));
    second.pending = &added;                    /* another port does not count */
    CHECK(!known_disks_ready(hcs, 2));
    added.next = &boot;
    CHECK(known_disks_ready(hcs, 2));
    CHECK(!known_disks_ready(hcs, 1));          /* its controller did not start */
    boot.dev.failed = 1;
    CHECK(!known_disks_ready(hcs, 2));
    CHECK_EQ(disk_ports(&second, 1), 6);        /* the next boot still waits for it */
    boot.dev.failed = 0;
    second.failed = 1;
    CHECK(!known_disks_ready(hcs, 2));
    previous_disks[0] = previous_disks[2] = 0;
}

static void test_idempotent_exposure(void)
{
    xhci_hc_t hc = { .name = "live" };
    g_live_hcs[0] = &hc;
    g_live_hc_count = 1;
    CHECK_ST(usbboot_expose_block_io(), EFI_SUCCESS);
    g_live_hcs[0] = NULL;
    g_live_hc_count = 0;
}

static void test_ep0_diagnostics(void)
{
    xhci_trb_t ep0[RING_TRBS] = { 0 }, events[ER_TRBS] = { 0 }, cmd[RING_TRBS] = { 0 };
    UINT32 ctx[16] = { [8] = EP_STOPPED };
    xhci_hc_t hc = {
        .name = "0:20.7 BAR4 (LiberNT 0:21.0)", .op = 0x1000, .db = 0x1100, .ir0 = 0x1200,
        .cmd = { .phys = 0x8000, .trbs = cmd, .pcs = 1 }, .er = events, .er_ccs = 1, .ctx_sz = 32
    };
    usb_msc_t dev = {
        .hc = &hc, .slot_id = 2, .port = 5, .dev_ctx = (UINT8 *)ctx, .ep0 = { .phys = 0xc000, .trbs = ep0, .pcs = 1 }
    };
    const UINT32 ep0_event = TRB_TYPE(TRB_EV_XFER) | (2U << 24) | (1U << 16) | 1;
    const char * const stages[] = {
        "setup stage failed (cc 4)", "data stage failed (cc 4)", "status stage failed (cc 4)"
    };
    UINT32 got = 0;

    for (UINTN i = 0; i < sizeof(stages) / sizeof(stages[0]); i++) {
        dev.ep0.enq = hc.er_deq = hc.cmd.enq = 0;
        events[0] = (xhci_trb_t){ 0xc000 + 16 * i, 4U << 24, ep0_event };
        events[1] = (xhci_trb_t){ 0x8000, CC_SUCCESS << 24, TRB_TYPE(TRB_EV_CMD) | 1 };
        unit_log_reset();
        CHECK_EQ(xhci_ctrl_xfer(&dev, 0x80, 0x06, 0x0304, 0x0409, NULL, 16, &got), -1);
        CHECK(strstr(unit_log, "0:20.7 BAR4 (LiberNT 0:21.0): root port 5 slot 2 EP0") != NULL);
        CHECK(strstr(unit_log, "bmRequestType=80 bRequest=06 wValue=0304 wIndex=0409 wLength=16") != NULL);
        CHECK(strstr(unit_log, stages[i]) != NULL);
        CHECK(!hc.failed);
    }

    events[2] = (xhci_trb_t){ 0xc050, CC_SUCCESS << 24, ep0_event };
    unit_log_reset();
    CHECK_EQ(xhci_ctrl_xfer(&dev, 0x80, 0x06, 0x0304, 0x0409, NULL, 16, &got), 0);
    CHECK_EQ(got, 16);
    CHECK(unit_log[0] == '\0');

    unit_log_reset();
    CHECK_EQ(xhci_ctrl_xfer(&dev, 0x00, 0x09, 1, 0, NULL, 0, NULL), -1);
    CHECK(strstr(unit_log, "root port 5 slot 2 EP0") != NULL);
    CHECK(strstr(unit_log, "bmRequestType=00 bRequest=09 wValue=0001 wIndex=0000 wLength=0") != NULL);
    CHECK(strstr(unit_log, "timed out (stage unknown)") != NULL);
    CHECK(hc.failed);           /* the recovery command got no answer either */
}

static void sim_start(xhci_hc_t *hc, UINT32 speed)
{
    memset(&sim, 0, sizeof(sim));
    sim.sts = USBSTS_HALTED;
    sim.speed = speed;
    sim.portsc = PORTSC_CCS | PORTSC_PED | PORTSC_PP;
    for (UINTN i = 0; i < sizeof(sim.disk); i++)
        sim.disk[i] = (UINT8)(i * 7 + (i >> 9) * 13);
    CHECK_ST(xhci_init(hc, "sim", SIM_BASE), EFI_SUCCESS);
}

/* Start the controller and enumerate its device. */
static void sim_attach(xhci_hc_t *hc, usb_msc_t *dev, UINT32 speed)
{
    UINT8 max_lun;

    sim_start(hc, speed);
    CHECK_EQ(probe_port_msc(hc, 1, dev, &max_lun), 1);
    CHECK_EQ(max_lun, 0);
}

static int sim_rw(usb_msc_t *dev, UINT32 lba, UINT32 count, UINT8 *buf, int is_write)
{
    return usb_rw_blocks(dev, 512, lba, count, buf, is_write);
}

static UINT8 sim_buf[4U << 20];

static void test_device_recovery(void)
{
    xhci_hc_t hc;
    usb_msc_t dev;

    sim_attach(&hc, &dev, 3);
    CHECK_EQ(sim_rw(&dev, 3, 300, sim_buf, 0), 0);
    CHECK(!memcmp(sim_buf, sim.disk + 3 * 512, 300 * 512));

    /* A transfer that never completes costs one reset recovery, not the controller. */
    for (UINT32 ep = SIM_DCI_OUT; ep <= SIM_DCI_IN; ep++) {
        for (UINT32 is_write = 0; is_write < 2; is_write++) {
            UINT32 resets = sim.tag_resets;
            memset(sim_buf, 0, sizeof(sim_buf));
            sim.hang_ep = ep;
            sim.hang_xfers = 1;
            CHECK_EQ(sim_rw(&dev, 40, 100, sim_buf, (int)is_write), 0);
            CHECK(!memcmp(sim_buf, sim.disk + 40 * 512, 100 * 512));
            CHECK_EQ(sim.tag_resets, resets + 1);
            CHECK(!hc.failed && !dev.failed);
        }
    }

    /* Data stage STALL: clear the halt, read the CSW, retry. */
    sim.stall_data = 1;
    CHECK_EQ(sim_rw(&dev, 60, 8, sim_buf, 0), 0);
    CHECK(!memcmp(sim_buf, sim.disk + 60 * 512, 8 * 512));

    /* A control timeout only fails the request. */
    sim.hang_ep = 1;
    sim.hang_xfers = 1;
    CHECK_EQ(xhci_ctrl_xfer(&dev, 0x00, 0x09, 1, 0, NULL, 0, NULL), -1);
    CHECK_EQ(xhci_ctrl_xfer(&dev, 0x00, 0x09, 1, 0, NULL, 0, NULL), 0);

    /* A device that stays silent is given up; Reset() may bring it back. */
    sim.hang_xfers = 100;
    CHECK(bot_fail(&dev) != 0);
    CHECK(dev.failed && !hc.failed);
    CHECK(sim_rw(&dev, 0, 1, sim_buf, 0) != 0);
    sim.hang_xfers = 0;
    dev.failed = 0;
    (void)bot_fail(&dev);
    CHECK(!dev.failed);
    CHECK_EQ(sim_rw(&dev, 0, 1, sim_buf, 0), 0);

    /* An endpoint that cannot be stopped costs the slot, still not the controller. */
    sim.hang_xfers = 1;
    sim.bad_eps = 1;
    CHECK_EQ(xhci_ctrl_xfer(&dev, 0x00, 0x09, 1, 0, NULL, 0, NULL), -1);
    CHECK_EQ(dev.slot_id, 0);
    CHECK_EQ(sim.slot, 0);
    CHECK(dev_gone(&dev) && !hc.failed);
    CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);

    /* A slot that cannot be disabled still owns its context: that fails the controller. */
    sim_attach(&hc, &dev, 3);
    sim.no_disable = 1;
    disable_slot(&hc, dev.slot_id);
    CHECK(hc.failed);
    CHECK_EQ(hc.dcbaa[dev.slot_id], dev.dev_ctx_phys);
    CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);

    /* Optional GET_MAX_LUN can legitimately stall. */
    sim_start(&hc, 3);
    sim.no_max_lun = 1;
    unit_log_reset();
    CHECK_EQ(probe_port_msc(&hc, 1, &dev, &(UINT8){ 0 }), 1);
    CHECK(strstr(unit_log, "stage failed") == NULL);
    CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
}

static void test_large_transfers(void)
{
    static UINT8 pattern[sizeof(sim.disk)];
    xhci_hc_t hc;
    usb_msc_t dev;

    for (UINTN i = 0; i < sizeof(pattern); i++)
        pattern[i] = (UINT8)(i * 11 + (i >> 16) * 5);
    for (UINT32 speed = 3; speed <= 4; speed++) {
        sim_attach(&hc, &dev, speed);
        CHECK_EQ(hc.bounce_phys & 0xFFFFU, 0);
        CHECK(hc.bounce_phys + BOUNCE_BYTES <= DMA_MAX_ADDR);
        /* Odd sizes and enough rounds to place the Link TRB everywhere in a TD. */
        for (UINT32 i = 0; i < 80; i++) {
            UINT32 lba = i * 3, count = 1 + (i * 397) % 6000;
            int is_write = i % 3 == 2;
            const UINT8 *src = is_write ? pattern : sim.disk + lba * 512;
            memcpy(sim_buf, is_write ? src : pattern, count * 512);
            CHECK_EQ(sim_rw(&dev, lba, count, sim_buf, is_write), 0);
            CHECK(!memcmp(is_write ? sim.disk + lba * 512 : sim_buf, src, count * 512));
        }
        CHECK_EQ(sim.max_xfer, speed == 4 ? 0x100000 : 120 * 1024);
        CHECK_EQ(sim.tag_resets, 0);
        CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
    }

    /* TD Size of the first of 16 TRBs, new and old definition; both saturate. */
    for (UINT32 old = 0; old < 2; old++) {
        sim_start(&hc, 4);
        CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
        sim.old_hci = old;
        CHECK_ST(xhci_init(&hc, "sim", SIM_BASE), EFI_SUCCESS);
        CHECK_EQ(probe_port_msc(&hc, 1, &dev, &(UINT8){ 0 }), 1);
        UINT32 at = dev.in_ring.enq;
        dev.ep_in_mps = 1024;
        CHECK_EQ(sim_rw(&dev, 0, (65536 + 5 * 1024) / 512, sim_buf, 0), 0);
        CHECK_EQ(dev.in_ring.trbs[at].status >> 17, old ? 31 : 5);
        CHECK_EQ(dev.in_ring.trbs[at + 1].status, 5 * 1024);
        CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
    }

    /* A short packet in any TRB: exact count, and its second event disturbs nothing. */
    sim_attach(&hc, &dev, 4);
    for (UINT32 short_by = 512; short_by <= 0x100000; short_by += 512 * 61) {
        UINT8 cdb[10] = { 0x28, 0, 0, 0, 0, 0, 0, 8, 0, 0 }, st = 1;
        UINT32 actual = 0;
        sim.short_by = short_by;
        CHECK_EQ(bot_cmd(&dev, cdb, 10, 1, sim_buf, 0x100000, &st, &actual), 0);
        CHECK_EQ(actual, 0x100000 - short_by);
        CHECK(!memcmp(sim_buf, sim.disk, actual));
    }
    CHECK_EQ(sim.tag_resets, 0);

    /* After an error the rest of the request uses small commands. */
    sim.hang_ep = SIM_DCI_IN;
    sim.hang_xfers = 1;
    sim.scsi_count[0x28] = 0;
    CHECK_EQ(sim_rw(&dev, 0, 4096, sim_buf, 0), 0);
    CHECK_EQ(sim.scsi_count[0x28], 1 + 32);
    CHECK(!memcmp(sim_buf, sim.disk, 4096 * 512));
    CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
}

static void test_enumeration_retry(void)
{
    xhci_hc_t hc;
    usb_msc_t dev;
    UINT8 max_lun;

    for (UINT32 speed = 1; speed <= 4; speed++) {
        if (speed == 2)
            continue;
        sim_attach(&hc, &dev, speed);
        CHECK_EQ(sim_ctx(1)[1] >> 16, speed == 4 ? 512 : 64);
        CHECK_EQ(sim.port_resets, 0);
        UINTN allocs = hc.nallocs;
        CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);

        sim_start(&hc, speed);
        sim.fail_addr = 2;
        CHECK_EQ(probe_port_msc(&hc, 1, &dev, &max_lun), 1);
        CHECK_EQ(sim.slots_used, 3);
        CHECK_EQ(sim.port_resets, 2);
        CHECK_EQ(hc.nallocs, allocs);       /* failed attempts give their memory back */
        CHECK_EQ(sim_rw(&dev, 1, 8, sim_buf, 0), 0);
        CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);

        sim_start(&hc, speed);
        sim.fail_addr = 100;
        CHECK_EQ(probe_port_msc(&hc, 1, &dev, &max_lun), 0);
        CHECK_EQ(sim.slot, 0);
        CHECK_EQ(sim.port_resets, ENUM_TRIES - 1);
        CHECK(!hc.failed);
        CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
    }

    /* Descriptor before SET_ADDRESS, for USB 2 only. */
    for (UINT32 speed = 1; speed <= 3; speed += 2) {
        sim_start(&hc, speed);
        sim.needs_desc = 1;
        CHECK_EQ(probe_port_msc(&hc, 1, &dev, &max_lun), 1);
        CHECK_EQ(sim.slots_used, 2);
        CHECK_EQ(sim_ctx(1)[1] >> 16, 64);
        CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
    }

    /* An answer lost in the middle of enumeration. */
    sim_start(&hc, 3);
    sim.hang_ep = 1;
    sim.hang_xfers = 1;
    CHECK_EQ(probe_port_msc(&hc, 1, &dev, &max_lun), 1);
    CHECK_EQ(sim.port_resets, 1);
    CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
}

static void test_spin_up(void)
{
    xhci_hc_t hc;
    usb_msc_t dev;
    UINT64 count, t0;
    UINT32 size;
    int read_only;

    sim_attach(&hc, &dev, 4);
    CHECK_EQ(probe_lun_ready(&dev, &count, &size, &read_only), 1);
    CHECK_EQ(count, SIM_BLOCKS);
    CHECK_EQ(size, 512);
    CHECK_EQ(sim.scsi_count[0x1B], 0);

    sim.needs_start = 1;            /* ready 8 s after START STOP UNIT */
    CHECK_EQ(probe_lun_ready(&dev, &count, &size, &read_only), 1);
    CHECK_EQ(sim.scsi_count[0x1B], 1);

    t0 = now;
    sim.ready_at = now + 60000000;  /* never */
    CHECK_EQ(probe_lun_ready(&dev, &count, &size, &read_only), 0);
    CHECK(now - t0 >= SPINUP_US && now - t0 < SPINUP_US + 1000000);

    t0 = now;
    sim.no_medium = 1;
    CHECK_EQ(probe_lun_ready(&dev, &count, &size, &read_only), 0);
    CHECK(now - t0 < 1500000);
    CHECK_EQ(sim.scsi_count[0x1B], 1);
    CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
}

static void test_command_timeouts(void)
{
    static const struct { UINT8 opcode; UINT64 us; } cases[] = {
        { 0x35, 60000000 }, { 0x2A, 30000000 }, { 0x28, 30000000 }, { 0x00, 10000000 }
    };
    xhci_hc_t hc;
    usb_msc_t dev;

    sim_attach(&hc, &dev, 4);
    for (UINTN i = 0; i < ARRAY_SIZE(cases); i++) {
        UINT8 cdb[10] = { cases[i].opcode };
        UINT64 t0 = now;
        sim.hang_ep = SIM_DCI_IN;   /* status stage */
        sim.hang_xfers = 1;
        CHECK(bot_cmd(&dev, cdb, 10, 0, NULL, 0, NULL, NULL) != 0);
        CHECK(now - t0 >= cases[i].us && now - t0 < cases[i].us + 1000000);
        CHECK(!dev_gone(&dev));
    }
    CHECK_EQ(usb_flush_blocks(&dev), 0);
    CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
}

static void test_command_abort(void)
{
    xhci_hc_t hc;
    usb_msc_t dev;
    UINT32 slot = 0;

    sim_attach(&hc, &dev, 3);
    disable_slot(&hc, dev.slot_id);

    /* Cover every ring position, including the TRB before the Link. */
    for (UINT32 i = 0; i < 2 * RING_TRBS; i++) {
        sim.hang_cmd = TRB_ENABLE_SLOT;
        sim.hang_cmds = 1;
        CHECK_EQ(xhci_cmd(&hc, 0, TRB_TYPE(TRB_ENABLE_SLOT), &slot), CC_CMD_ABORTED);
        CHECK(!hc.failed);
        CHECK_EQ(xhci_cmd(&hc, 0, TRB_TYPE(TRB_CMD_NOOP), NULL), CC_SUCCESS);
    }
    CHECK_EQ(xhci_cmd(&hc, 0, TRB_TYPE(TRB_ENABLE_SLOT), &slot), CC_SUCCESS);
    CHECK_EQ(slot, sim.slot);

    sim.hang_cmds = 1;
    sim.no_abort = 1;
    CHECK_EQ(xhci_cmd(&hc, 0, TRB_TYPE(TRB_ENABLE_SLOT), &slot), 0);
    CHECK(hc.failed);
    CHECK_ST(xhci_teardown(&hc), EFI_SUCCESS);
}

int main(void)
{
    setenv("UNIT_QUIET", "1", 1);
    unit_setup_bs();
    test_data_completion();
    test_dma_handoff();
    test_port_readiness();
    test_pending_block_io();
    test_known_disks();
    test_idempotent_exposure();
    test_ep0_diagnostics();
    test_device_recovery();
    test_large_transfers();
    test_enumeration_retry();
    test_spin_up();
    test_command_timeouts();
    test_command_abort();
    return unit_report();
}
