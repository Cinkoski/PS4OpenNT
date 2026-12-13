/*
 * icc.c - minimal polled ICC (EMC mailbox) client, bare metal, no IRQs.
 * Protocol from linux drivers/ps4/sb-icc.c + ps4sb.h:
 *   doorbell/status registers: Baikal  0:20.4 BAR2 + 0x107800,
 *                              Aeolia/Belize 0:20.4 BAR4 + 0x184000;
 *   mailbox in SPM: 0:20.6 BAR5 + 0x2c000, request at +0, reply at +0x800,
 *   each buffer has FULL at +0x7f0 and EMPTY at +0x7f4.
 * Request: EMPTY=0, write message, FULL=1, DOORBELL=SEND. The EMC answers
 * with STATUS.SEND set and the reply buffer FULL=1; we clear STATUS, read
 * it and give the buffer back (FULL=0, EMPTY=1, DOORBELL=ACK).
 * Every wait has a TSC timeout; three failed commands in a row disable ICC.
 * Used for read-only queries, the LED (9:0x20), the buzzer (9:0) and the
 * HDMI bridge command queue (0x10:0, see bridge.c).
 */
#include "icc.h"

#define ICC_MAGIC        0x42
#define ICC_REPLY        0x4000
#define ICC_EVENT        0x8000
#define ICC_MIN_SIZE     0x20
#define ICC_REG_DOORBELL 0x804
#define ICC_REG_STATUS   0x814
#define ICC_SEND         0x01
#define ICC_ACK          0x02
#define ICC_SPM_BASE     0x2c000
#define ICC_SPM_REQUEST  0x0
#define ICC_SPM_REPLY    0x800

struct icc_state icc;

static u32 icc_rx32[ICC_MAX_SIZE / 4];
static u32 icc_tx32[ICC_MAX_SIZE / 4];
#define icc_rx ((u8 *)icc_rx32)

static u32 icc_rd(u64 a) { return *(volatile u32 *)(icc.va + a); }
static void icc_wr(u64 a, u32 v) { *(volatile u32 *)(icc.va + a) = v; }

static u16 icc_checksum(const u8 *data, u32 len)
{
    u16 sum = 0;

    for (u32 i = 0; i < len; i++)
        if (i != 10 && i != 11)
            sum += data[i];
    return sum;
}

static u64 pci_bar(u32 d, u32 f, u32 i)
{
    u32 lo = d_pci_rd(0, d, f, 0x10 + i * 4);
    u64 a = lo & ~0xFUL;
    if ((lo & 1) == 0 && ((lo >> 1) & 3) == 2 && i < 5)
        a |= (u64)d_pci_rd(0, d, f, 0x14 + i * 4) << 32;
    return (lo & 1) ? 0 : a;
}

static void pci_mem_on(u32 d, u32 f)
{
    u32 c = d_pci_rd(0, d, f, 4);
    if (!(c & 2))
        d_pci_wr(0, d, f, 4, (c & 0xFFFF) | 2);
}

/* Locate the ICC registers and mailbox; 0 if this is not a PS4. */
static int icc_find(void)
{
    u32 id = d_pci_rd(0, 0x14, 4, 0), mid = d_pci_rd(0, 0x14, 6, 0);
    u64 bar;

    if ((id & 0xFFFF) != 0x104D || (mid & 0xFFFF) != 0x104D)
        return 0;
    if (id >> 16 == 0x90DB)
        bar = pci_bar(0x14, 4, 2), icc.regs = bar + 0x107800;
    else if (id >> 16 == 0x90A1 || id >> 16 == 0x90CC)
        bar = pci_bar(0x14, 4, 4), icc.regs = bar + 0x184000;
    else
        return 0;
    icc.spm = pci_bar(0x14, 6, 5);
    dprintf("icc: pcie bar=%#lx spm bar=%#lx\n", bar, icc.spm);
    if (!bar || !icc.spm)
        return 0;
    icc.spm += ICC_SPM_BASE;
    pci_mem_on(0x14, 4);
    pci_mem_on(0x14, 6);
    return 1;
}

static void icc_release_reply(void)
{
    icc_wr(icc.spm + ICC_SPM_REPLY + BUF_FULL, 0);
    icc_wr(icc.spm + ICC_SPM_REPLY + BUF_EMPTY, 1);
    icc_wr(icc.regs + ICC_REG_DOORBELL, ICC_ACK);
}

/* Read the message in the reply buffer into icc_rx; returns its length. */
static u32 icc_fetch(void)
{
    u32 len;

    for (u32 k = 0; k < ICC_HDR_SIZE; k += 4)
        icc_rx32[k / 4] = icc_rd(icc.spm + ICC_SPM_REPLY + k);
    len = icc_rx[8] | icc_rx[9] << 8;
    if (len < ICC_HDR_SIZE)
        len = ICC_HDR_SIZE;
    if (len > ICC_MAX_SIZE)
        len = ICC_MAX_SIZE;
    for (u32 k = ICC_HDR_SIZE; k < len; k += 4)
        icc_rx32[k / 4] = icc_rd(icc.spm + ICC_SPM_REPLY + k);
    return len;
}

static int icc_fail(const char *why)
{
    dprintf("icc: %s\n", why);
    if (++icc.fails >= 3) {
        dlog("icc: giving up\n");
        icc.ok = 0;
    }
    return -1;
}

int icc_cmd(u8 major, u16 minor, const void *data, u32 len, void *reply, u32 rlen, u32 timeout_ms)
{
    u32 size = ICC_HDR_SIZE + len, st;
    u8 *m = (u8 *)icc_tx32;
    const u8 *dt = data;
    u8 *rp = reply;
    u64 t;

    if (!icc.ok || icc.busy || len > ICC_MAX_SIZE - ICC_HDR_SIZE)
        return -1;
    icc.busy = 1;

    /* Drop anything stale (old reply or event nobody consumed). */
    st = icc_rd(icc.regs + ICC_REG_STATUS);
    if (st & (ICC_SEND | ICC_ACK))
        icc_wr(icc.regs + ICC_REG_STATUS, st & (ICC_SEND | ICC_ACK));
    if (icc_rd(icc.spm + ICC_SPM_REPLY + BUF_FULL) == 1) {
        dlog("icc: dropping stale message\n");
        icc_release_reply();
    }

    t = d_rdtsc();
    while (icc_rd(icc.spm + ICC_SPM_REQUEST + BUF_EMPTY) != 1 ||
           icc_rd(icc.spm + ICC_SPM_REQUEST + BUF_FULL) != 0)
        if (d_rdtsc() - t > 200 * DISP_TSC_MS) {
            dprintf("icc: request buffer busy, empty=%#x\n", icc_rd(icc.spm + ICC_SPM_REQUEST + BUF_EMPTY));
            icc.busy = 0;
            return icc_fail("busy");
        }

    if (size < ICC_MIN_SIZE)
        size = ICC_MIN_SIZE;
    /* Pad only the 32-bit mailbox writes, not the ICC header length. */
    d_memset(icc_tx32, 0, (size + 3) & ~3u);
    m[0] = ICC_MAGIC;
    m[1] = major;
    m[2] = (u8)minor;
    m[3] = (u8)(minor >> 8);
    m[6] = (u8)++icc.cookie;
    m[7] = (u8)(icc.cookie >> 8);
    m[8] = (u8)size;
    m[9] = (u8)(size >> 8);
    for (u32 k = 0; k < len; k++)
        m[ICC_HDR_SIZE + k] = dt[k];
    u16 sum = icc_checksum(m, ICC_HDR_SIZE + len);
    m[10] = (u8)sum;
    m[11] = (u8)(sum >> 8);

    icc_wr(icc.spm + ICC_SPM_REQUEST + BUF_EMPTY, 0);
    for (u32 k = 0; k < size; k += 4)
        icc_wr(icc.spm + ICC_SPM_REQUEST + k, icc_tx32[k / 4]);
    icc_wr(icc.spm + ICC_SPM_REQUEST + BUF_FULL, 1);
    icc_wr(icc.regs + ICC_REG_DOORBELL, ICC_SEND);

    t = d_rdtsc();
    for (;;) {
        u32 n, plen;
        u16 rminor, rcookie, rsum;

        if (d_rdtsc() - t > timeout_ms * DISP_TSC_MS) {
            icc.busy = 0;
            return icc_fail("timeout");
        }
        st = icc_rd(icc.regs + ICC_REG_STATUS);
        if (st & ICC_ACK)
            icc_wr(icc.regs + ICC_REG_STATUS, ICC_ACK);
        if (!(st & ICC_SEND) && icc_rd(icc.spm + ICC_SPM_REPLY + BUF_FULL) != 1) {
            __asm__ volatile("pause");
            continue;
        }
        if (st & ICC_SEND)
            icc_wr(icc.regs + ICC_REG_STATUS, ICC_SEND);
        if (icc_rd(icc.spm + ICC_SPM_REPLY + BUF_FULL) != 1)
            continue;
        n = icc_fetch();
        icc_release_reply();
        rminor = icc_rx[2] | icc_rx[3] << 8;
        rcookie = icc_rx[6] | icc_rx[7] << 8;
        rsum = icc_rx[10] | icc_rx[11] << 8;
        if (rminor & ICC_EVENT) {
            dprintf("icc: event %x:%x\n", icc_rx[1], rminor);
            continue;
        }
        if (icc_rx[0] != ICC_MAGIC || !(rminor & ICC_REPLY) || rcookie != icc.cookie) {
            dprintf("icc: unexpected message, hdr=%08x %08x\n", icc_rx32[0], icc_rx32[1]);
            continue;
        }
        icc.busy = 0;
        if (icc_checksum(icc_rx, n) != rsum) {
            dprintf("icc: checksum mismatch %04x/%04x\n",
                    rsum, icc_checksum(icc_rx, n));
            return icc_fail("checksum mismatch");
        }
        if (icc_rx[1] != major || rminor != (minor | ICC_REPLY))
            return icc_fail("major/minor mismatch");
        plen = n - ICC_HDR_SIZE;
        for (u32 k = 0; k < plen && k < rlen; k++)
            rp[k] = icc_rx[ICC_HDR_SIZE + k];
        icc.fails = 0;
        return (int)plen;
    }
}

/* LED payloads from linux drivers/ps4/ps4-led.c (ICC 9:0x20, 35 bytes). */
const u8 led_off[35] = {
    0x03, 0x01, 0x00, 0x00, 0x10, 0x01, 0x02, 0x00, 0x02, 0x01, 0x00, 0x11,
    0x01, 0x02, 0x00, 0x02, 0x01, 0x00, 0x02, 0x03, 0x01, 0x00, 0x04, 0x01,
    0xbf, 0x02, 0x00, 0x05, 0x01, 0xff, 0x02, 0x00, 0x05, 0x01, 0xff
};
const u8 led_blue[35] = {
    0x03, 0x01, 0x00, 0x00, 0x10, 0x01, 0x02, 0xff, 0x02, 0x01, 0x00, 0x11,
    0x01, 0x02, 0x00, 0x02, 0x01, 0x00, 0x02, 0x03, 0x01, 0x00, 0x04, 0x01,
    0xbf, 0x02, 0x00, 0x05, 0x01, 0xff, 0x02, 0x00, 0x05, 0x01, 0xff
};
const u8 led_white[35] = {
    0x03, 0x01, 0x00, 0x00, 0x10, 0x01, 0x02, 0x00, 0x02, 0x01, 0x00, 0x11,
    0x01, 0x02, 0xff, 0x02, 0x01, 0x00, 0x02, 0x03, 0x01, 0x00, 0x04, 0x01,
    0xbf, 0x02, 0x00, 0x05, 0x01, 0xff, 0x02, 0x00, 0x05, 0x01, 0xff
};
const u8 led_orange[35] = {
    0x03, 0x01, 0x00, 0x00, 0x10, 0x01, 0x02, 0x00, 0x02, 0x01, 0x00, 0x11,
    0x01, 0x02, 0x00, 0x02, 0x01, 0x00, 0x02, 0x03, 0x02, 0xff, 0x02, 0x01,
    0x00, 0x02, 0xff, 0x05, 0x01, 0xff, 0x02, 0xff, 0x05, 0x01, 0x00
};

int icc_led(const u8 *p)
{
    u8 r[0x30];
    int n;

    d_memset(r, 0, sizeof(r));
    n = icc_cmd(9, 0x20, p, 35, r, sizeof(r), 1000);
    if (n >= 2 && (r[0] || r[1])) {
        dprintf("icc: LED status=%02x%02x\n", r[0], r[1]);
        return -1;
    }
    return n < 0 ? -1 : 0;
}

int icc_beep(void)
{
    static const u8 one = 1;
    u8 r[16];
    return icc_cmd(9, 0, &one, 1, r, sizeof(r), 1000) < 0 ? -1 : 0;
}

int icc_init(u64 limit, u64 va)
{
    u8 r[0x30];
    int n;

    icc.va = va;
    if (!icc.found && !icc_find())
        return 0;
    icc.found = 1;
    if (icc.regs + 0x1000 > limit || icc.spm + 0x1000 > limit) {
        dlog("icc: mailbox not mapped yet\n");
        return 0;
    }
    dprintf("icc: regs=%#lx spm=%#lx status=%#x req e/f=%x/%x rep e/f=%x/%x\n",
            icc.regs, icc.spm, icc_rd(icc.regs + ICC_REG_STATUS),
            icc_rd(icc.spm + ICC_SPM_REQUEST + BUF_EMPTY), icc_rd(icc.spm + ICC_SPM_REQUEST + BUF_FULL),
            icc_rd(icc.spm + ICC_SPM_REPLY + BUF_EMPTY), icc_rd(icc.spm + ICC_SPM_REPLY + BUF_FULL));
    icc.ok = 1;
    n = icc_cmd(2, 6, 0, 0, r, sizeof(r), 1000);    /* firmware version query */
    if (n < 0 && icc.ok) {
        static const u8 svc = 0x10;
        dlog("icc: fw query failed, service init + retry\n");
        icc_cmd(1, 0, &svc, 1, r, sizeof(r), 1000);
        n = icc_cmd(2, 6, 0, 0, r, sizeof(r), 1000);
    }
    if (n >= 0) {
        dlog("icc: fw");
        for (int k = 0; k < n && k < 16; k++)
            dprintf(" %02x", r[k]);
        dlog("\n");
        icc.fails = 0;
    }
    return icc.ok;
}
