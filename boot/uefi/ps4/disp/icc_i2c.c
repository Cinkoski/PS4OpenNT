/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * icc_i2c.c - builds and executes I2C command queues of the EMC.
 *
 * Request: { code, length (LE16), command count } then the commands, each
 * { major, command length, minor, item count } followed by equal-sized items.
 */
#include "icc_i2c.h"
#include "icc.h"

#define ICC_MAJOR_I2C   0x10
#define QUEUE_CODE      4

#define REQ_HDR         4       /* request header */
#define CMD_HDR         4       /* command header */
#define CMD_MAX         255     /* the command length is one byte */
#define RSP_MIN         5       /* status[2], two unknown bytes, count */
#define RSP_DATA        8       /* data of a single read */

/* Byte offsets inside a command header. */
enum { CMD_MAJOR, CMD_LEN, CMD_MINOR, CMD_ITEMS };

/* Operation type: major in the high byte, minor in the low byte. */
enum {
    OP_READ        = 0x0101,
    OP_WRITE       = 0x0202,
    OP_WRITE_BITS  = 0x0203,
    OP_PAUSE       = 0x0301,
    OP_UNTIL_SET   = 0x0302,
    OP_UNTIL_CLEAR = 0x0303,
};

void cq_init(struct icc_i2c_q *q, u8 code)
{
    d_memset(q->req, 0, REQ_HDR);
    q->req[0] = code;
    q->used = REQ_HDR;
    q->open = 0;
    q->ncmds = 0;
    q->overflow = 0;
}

/* Append an item, extending the newest command if it has the same type. */
static void put_item(struct icc_i2c_q *q, u32 op, const u8 *item, u32 size)
{
    u8 major = (u8)(op >> 8), minor = (u8)op;
    u8 *cmd = &q->req[q->open];
    int extend = q->open && cmd[CMD_MAJOR] == major && cmd[CMD_MINOR] == minor;
    u32 need = extend ? size : CMD_HDR + size;

    if (q->overflow)
        return;
    if (q->used + need > sizeof(q->req) || (extend && cmd[CMD_LEN] + size > CMD_MAX)) {
        q->overflow = 1;
        return;
    }
    if (!extend) {
        q->open = q->used;
        q->used += CMD_HDR;
        q->ncmds++;
        cmd = &q->req[q->open];
        cmd[CMD_MAJOR] = major;
        cmd[CMD_LEN] = CMD_HDR;
        cmd[CMD_MINOR] = minor;
        cmd[CMD_ITEMS] = 0;
    }
    d_memcpy(&q->req[q->used], item, size);
    q->used += size;
    cmd[CMD_LEN] = (u8)(cmd[CMD_LEN] + size);
    cmd[CMD_ITEMS]++;
}

/* Every register operation: a lead byte, the address (high byte first), then
 * one byte, or two for a masked write. */
static void put_reg_op(struct icc_i2c_q *q, u32 op, u8 lead, u16 addr, u8 b3, u8 b4)
{
    u8 item[5] = { lead, (u8)(addr >> 8), (u8)addr, b3, b4 };

    put_item(q, op, item, op == OP_WRITE_BITS ? 5 : 4);
}

void cq_readreg(struct icc_i2c_q *q, u16 addr, u8 count)
{
    put_reg_op(q, OP_READ, count, addr, 0, 0);
}

void cq_writereg(struct icc_i2c_q *q, u16 addr, u8 data)
{
    put_reg_op(q, OP_WRITE, 1, addr, data, 0);
}

void cq_writebits(struct icc_i2c_q *q, u16 addr, u8 data, u8 mask)
{
    put_reg_op(q, OP_WRITE_BITS, 1, addr, data, mask);
}

void cq_until_set(struct icc_i2c_q *q, u16 addr, u8 mask)
{
    put_reg_op(q, OP_UNTIL_SET, 0, addr, mask, 0);
}

void cq_until_clear(struct icc_i2c_q *q, u16 addr, u8 mask)
{
    put_reg_op(q, OP_UNTIL_CLEAR, 0, addr, mask, 0);
}

void cq_pause(struct icc_i2c_q *q, u16 ms)
{
    /* Unlike an address, the time goes low byte first. */
    u8 item[4] = { 0, (u8)ms, (u8)(ms >> 8), 0 };

    put_item(q, OP_PAUSE, item, sizeof(item));
}

int cq_exec(struct icc_i2c_q *q, u32 timeout_ms)
{
    const u8 *r = q->rsp;
    int len;

    q->st[0] = q->st[1] = 0;
    if (!q->ncmds)
        return 0;
    if (q->overflow) {
        dprintf("icc-i2c: queue too large, not sent (%u bytes)\n", q->used);
        return ICC_I2C_E_OVERFLOW;
    }

    q->req[1] = (u8)q->used;
    q->req[2] = (u8)(q->used >> 8);
    q->req[3] = q->ncmds;
    len = icc_cmd(ICC_MAJOR_I2C, 0, q->req, q->used, q->rsp, sizeof(q->rsp), timeout_ms);
    if (len < 0) {
        dprintf("icc-i2c: no reply to a queue of %u commands\n", q->ncmds);
        return ICC_I2C_E_ICC;
    }
    if (len < RSP_MIN) {
        dprintf("icc-i2c: truncated reply, %dB\n", len);
        return ICC_I2C_E_SHORT;
    }

    q->st[0] = r[0];
    q->st[1] = r[1];
    if (r[0] || r[1]) {
        dprintf("icc-i2c: queue status %02x %02x, hdr[2..4] %02x %02x %02x, %dB\n",
                r[0], r[1], r[2], r[3], r[4], len);
        return ICC_I2C_E_STATUS;
    }
    return len;
}

int icc_i2c_read(struct icc_i2c_q *q, u16 addr, u8 *buf, u8 n, u32 timeout_ms)
{
    int len;

    cq_init(q, QUEUE_CODE);
    cq_readreg(q, addr, n);
    len = cq_exec(q, timeout_ms);
    if (len < 0)
        return len;
    if (len < RSP_DATA + n) {
        dprintf("icc-i2c: read %04x: only %dB in the reply\n", addr, len);
        return ICC_I2C_E_SHORT;
    }
    d_memcpy(buf, &q->rsp[RSP_DATA], n);
    return len;
}
