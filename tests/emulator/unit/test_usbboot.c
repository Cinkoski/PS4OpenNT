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

static UINT32 read_reg(UINT64 addr)
{
    UINTN i = (addr >> 12) - 1;
    return (addr & 4) ? controllers[i].sts : controllers[i].cmd;
}

static void write_reg(UINT64 addr, UINT32 value)
{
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
    CHECK_EQ(addr, 0x4000);
    CHECK_EQ(pages, 1);
    freed++;
    return EFI_SUCCESS;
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
    xhci_trb_t ep0[RING_TRBS] = { 0 }, events[ER_TRBS] = { 0 };
    xhci_hc_t hc = {
        .name = "0:20.7 BAR4 (LiberNT 0:21.0)", .op = 0x1000, .db = 0x1100, .ir0 = 0x1200,
        .er = events, .er_ccs = 1
    };
    usb_msc_t dev = {
        .hc = &hc, .slot_id = 2, .port = 5, .ep0 = { .phys = 0xc000, .trbs = ep0, .pcs = 1 }
    };
    const UINT32 ep0_event = TRB_TYPE(TRB_EV_XFER) | (2U << 24) | (1U << 16) | 1;
    const char * const stages[] = {
        "setup stage failed (cc 4)", "data stage failed (cc 4)", "status stage failed (cc 4)"
    };
    UINT32 got = 0;

    for (UINTN i = 0; i < sizeof(stages) / sizeof(stages[0]); i++) {
        dev.ep0.enq = hc.er_deq = 0;
        events[0] = (xhci_trb_t){ 0xc000 + 16 * i, 4U << 24, ep0_event };
        unit_log_reset();
        CHECK_EQ(xhci_ctrl_xfer(&dev, 0x80, 0x06, 0x0304, 0x0409, NULL, 16, &got), -1);
        CHECK(strstr(unit_log, "0:20.7 BAR4 (LiberNT 0:21.0): root port 5 slot 2 EP0") != NULL);
        CHECK(strstr(unit_log, "bmRequestType=80 bRequest=06 wValue=0304 wIndex=0409 wLength=16") != NULL);
        CHECK(strstr(unit_log, stages[i]) != NULL);
        CHECK(!hc.failed);
    }

    events[1] = (xhci_trb_t){ 0xc050, CC_SUCCESS << 24, ep0_event };
    unit_log_reset();
    CHECK_EQ(xhci_ctrl_xfer(&dev, 0x80, 0x06, 0x0304, 0x0409, NULL, 16, &got), 0);
    CHECK_EQ(got, 16);
    CHECK(unit_log[0] == '\0');

    unit_log_reset();
    CHECK_EQ(xhci_ctrl_xfer(&dev, 0x00, 0x09, 1, 0, NULL, 0, NULL), -1);
    CHECK(strstr(unit_log, "root port 5 slot 2 EP0") != NULL);
    CHECK(strstr(unit_log, "bmRequestType=00 bRequest=09 wValue=0001 wIndex=0000 wLength=0") != NULL);
    CHECK(strstr(unit_log, "timed out (stage unknown)") != NULL);
    CHECK(hc.failed);
}

static void test_failed_recovery(void)
{
    xhci_trb_t cmd[RING_TRBS] = { 0 }, events[ER_TRBS] = { 0 }, in[RING_TRBS] = { 0 }, ep0[RING_TRBS] = { 0 };
    UINT64 dcbaa[2] = { 0, 0x4000 };
    UINT32 ctx[32] = { [8] = EP_HALTED, [16] = EP_HALTED };
    xhci_hc_t hc = {
        .name = "recovery", .op = 0x1000, .db = 0x1100, .ir0 = 0x1200, .dcbaa = dcbaa,
        .cmd = { .phys = 0x8000, .trbs = cmd, .pcs = 1 }, .er = events, .er_ccs = 1, .ctx_sz = 32
    };
    usb_msc_t dev = {
        .hc = &hc, .slot_id = 1, .dev_ctx = (UINT8 *)ctx, .dci_in = 2,
        .ep0 = { .phys = 0xc000, .trbs = ep0, .pcs = 1 },
        .in_ring = { .phys = 0xa000, .trbs = in, .pcs = 1 }
    };
    const UINT32 cmd_event = TRB_TYPE(TRB_EV_CMD) | 1;
    const UINT32 ep0_event = TRB_TYPE(TRB_EV_XFER) | (1U << 24) | (1U << 16) | 1;

    events[0] = (xhci_trb_t){ 0x8000, 19U << 24, cmd_event }; /* Context State Error */
    disable_slot(&hc, 1);
    CHECK(hc.failed);
    CHECK_EQ(dcbaa[1], 0x4000);
    CHECK_EQ(hc.cmd.enq, 1);
    disable_slot(&hc, 1);
    CHECK_EQ(hc.cmd.enq, 1);

    hc.failed = 0;
    disable_slot(&hc, 1);         /* no completion, still retain the context */
    CHECK(hc.failed);
    CHECK_EQ(dcbaa[1], 0x4000);
    hc.failed = 0;
    events[1] = (xhci_trb_t){ 0x8020, CC_SUCCESS << 24, cmd_event };
    disable_slot(&hc, 1);
    CHECK(!hc.failed);
    CHECK_EQ(dcbaa[1], 0);

    events[2] = (xhci_trb_t){ 0x8030, CC_SUCCESS << 24, cmd_event };
    events[3] = (xhci_trb_t){ 0x8040, 19U << 24, cmd_event };
    UINTN before = doorbells;
    CHECK(bot_clear_halt(&dev, 1, 0) != 0);
    CHECK(hc.failed);
    CHECK_EQ(doorbells, before + 2);  /* no CLEAR_FEATURE on EP0 after failed Set Dequeue */
    CHECK_EQ((cmd[3].ctrl >> 10) & 0x3f, TRB_RESET_EP);
    CHECK_EQ((cmd[4].ctrl >> 10) & 0x3f, TRB_SET_DEQ);
    CHECK(xhci_bulk_xfer(&dev, 1, 0xb000, 32, NULL, NULL, 100) != 0);
    CHECK_EQ(dev.in_ring.enq, 0);

    hc.failed = 0;
    CHECK(xhci_bulk_xfer(&dev, 1, 0xb000, 32, NULL, NULL, 100) != 0);
    CHECK(hc.failed);
    before = doorbells;
    CHECK(bot_fail(&dev) != 0);
    CHECK_EQ(doorbells, before);  /* timed-out transfer may still own the buffers */

    hc.failed = 0;
    events[4] = (xhci_trb_t){ 0xc000, CC_STALL << 24, ep0_event };
    events[5] = (xhci_trb_t){ 0x8050, CC_SUCCESS << 24, cmd_event };
    events[6] = (xhci_trb_t){ 0x8060, CC_SUCCESS << 24, cmd_event };
    unit_log_reset();
    CHECK(xhci_ctrl_xfer(&dev, 0xA1, 0xFE, 0, 0, NULL, 1, NULL) == -(int)CC_STALL);
    CHECK(!hc.failed);          /* optional GET_MAX_LUN can legitimately stall */
    CHECK(unit_log[0] == '\0');

    events[7] = (xhci_trb_t){ 0xc030, 4U << 24, ep0_event }; /* USB Transaction Error */
    before = doorbells;
    CHECK(bot_fail(&dev) != 0);
    CHECK(hc.failed);
    CHECK_EQ(doorbells, before + 1);  /* failed class reset: do not clear either halt */
}

int main(void)
{
    setenv("UNIT_QUIET", "1", 1);
    unit_setup_bs();
    test_data_completion();
    test_dma_handoff();
    test_port_readiness();
    test_pending_block_io();
    test_idempotent_exposure();
    test_ep0_diagnostics();
    test_failed_recovery();
    return unit_report();
}
