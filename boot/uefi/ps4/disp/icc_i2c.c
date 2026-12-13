/*
 * icc_i2c.c - EMC I2C command queue over ICC 0x10:0, see icc_i2c.h.
 * Port of the cq_* helpers of linux ps4_bridge.c.
 */
#include "icc.h"
#include "icc_i2c.h"

#define CMD_READ        1, 1
#define CMD_WRITE       2, 2
#define CMD_MASK        2, 3
#define CMD_DELAY       3, 1
#define CMD_WAIT_SET    3, 2
#define CMD_WAIT_CLEAR  3, 3

void cq_init(struct icc_i2c_q *q, u8 code)
{
    q->req[0] = code;
    q->req[3] = 0;
    q->p = q->req + 4;
    q->cmd = 0;
    q->overflow = 0;
}

/* Room for a command header plus n item bytes? */
static int cq_room(struct icc_i2c_q *q, u32 n)
{
    if (q->p + 4 + n > q->req + sizeof(q->req)) {
        q->overflow = 1;
        return 0;
    }
    return 1;
}

static void cq_close(struct icc_i2c_q *q)
{
    u64 len = (u64)(q->p - q->cmd);

    if (len > 0xff)
        q->overflow = 1;
    q->cmd[1] = (u8)len;
}

void cq_cmd(struct icc_i2c_q *q, u8 major, u8 minor)
{
    if (!q->cmd || q->cmd[0] != major || q->cmd[2] != minor) {
        if (q->cmd)
            cq_close(q);
        q->cmd = q->p;
        q->cmd[0] = major;
        q->cmd[1] = 0;
        q->cmd[2] = minor;
        q->cmd[3] = 1;
        q->req[3]++;
        q->p += 4;
    } else {
        q->cmd[3]++;
    }
}

static void cq_item(struct icc_i2c_q *q, u8 major, u8 minor, const u8 *b, u32 n)
{
    if (q->overflow || !cq_room(q, n))
        return;
    cq_cmd(q, major, minor);
    for (u32 i = 0; i < n; i++)
        *q->p++ = b[i];
}

void cq_read(struct icc_i2c_q *q, u16 addr, u8 count)
{
    u8 b[4] = { count, (u8)(addr >> 8), (u8)addr, 0 };
    cq_item(q, CMD_READ, b, 4);
}

void cq_writereg(struct icc_i2c_q *q, u16 addr, u8 data)
{
    u8 b[4] = { 1, (u8)(addr >> 8), (u8)addr, data };
    cq_item(q, CMD_WRITE, b, 4);
}

void cq_mask(struct icc_i2c_q *q, u16 addr, u8 value, u8 mask)
{
    u8 b[5] = { 1, (u8)(addr >> 8), (u8)addr, value, mask };
    cq_item(q, CMD_MASK, b, 5);
}

void cq_delay(struct icc_i2c_q *q, u16 ms)
{
    u8 b[4] = { 0, (u8)ms, (u8)(ms >> 8), 0 };
    cq_item(q, CMD_DELAY, b, 4);
}

void cq_wait_set(struct icc_i2c_q *q, u16 addr, u8 mask)
{
    u8 b[4] = { 0, (u8)(addr >> 8), (u8)addr, mask };
    cq_item(q, CMD_WAIT_SET, b, 4);
}

void cq_wait_clear(struct icc_i2c_q *q, u16 addr, u8 mask)
{
    u8 b[4] = { 0, (u8)(addr >> 8), (u8)addr, mask };
    cq_item(q, CMD_WAIT_CLEAR, b, 4);
}

int cq_exec(struct icc_i2c_q *q, u32 timeout_ms)
{
    u32 len;
    int res;

    q->st[0] = q->st[1] = 0;
    if (!q->cmd)
        return 0;
    cq_close(q);
    if (q->overflow) {
        dlog("icc-i2c: queue overflow\n");
        return ICC_I2C_E_OVERFLOW;
    }
    len = (u32)(q->p - q->req);
    q->req[1] = (u8)len;
    q->req[2] = (u8)(len >> 8);

    res = icc_cmd(ICC_I2C_SERVICE, 0, q->req, len, q->reply, sizeof(q->reply), timeout_ms);
    if (res < 0) {
        dlog("icc-i2c: icc command failed\n");
        return ICC_I2C_E_ICC;
    }
    if (res < 5) {
        dprintf("icc-i2c: short reply: %d\n", res);
        return ICC_I2C_E_SHORT;
    }
    q->st[0] = q->reply[0];
    q->st[1] = q->reply[1];
    if (q->st[0] || q->st[1]) {
        dprintf("icc-i2c: queue status %02x %02x, hdr[2..4] %02x %02x %02x, %dB\n",
                q->st[0], q->st[1], q->reply[2], q->reply[3], q->reply[4], res);
        return ICC_I2C_E_STATUS;
    }
    return res;
}

int icc_i2c_read(struct icc_i2c_q *q, u16 addr, u8 *buf, u8 n, u32 timeout_ms)
{
    int res;

    cq_init(q, 4);
    cq_read(q, addr, n);
    res = cq_exec(q, timeout_ms);
    if (res < 0)
        return res;
    if (res < ICC_I2C_READ_DATA + n) {
        dprintf("icc-i2c: read %#x: short reply %d\n", addr, res);
        return ICC_I2C_E_SHORT;
    }
    for (u32 i = 0; i < n; i++)
        buf[i] = q->reply[ICC_I2C_READ_DATA + i];
    return res;
}
