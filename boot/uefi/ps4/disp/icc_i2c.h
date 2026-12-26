/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * icc_i2c.h - command queues for the I2C master of the EMC, carried in one
 * ICC message each. Build a queue with the cq_* functions, then cq_exec() it.
 */
#ifndef DISP_ICC_I2C_H
#define DISP_ICC_I2C_H

#include "dint.h"

#define ICC_I2C_TIMEOUT_MS  15000

#define ICC_I2C_E_ICC       (-1)    /* ICC down, busy or reply timeout */
#define ICC_I2C_E_SHORT     (-2)    /* reply shorter than required */
#define ICC_I2C_E_STATUS    (-3)    /* non-zero status, see st[] */
#define ICC_I2C_E_OVERFLOW  (-4)    /* queue exceeded a size limit, not sent */

#define ICC_I2C_MSG_MAX     0x7e4   /* bytes, request and reply */

/* About 4 KiB: prefer static storage. */
struct icc_i2c_q {
    u8 st[2];                   /* status bytes of the latest execution */
    u8 overflow;                /* sticky until cq_init() */
    u8 ncmds;
    u32 used;                   /* request bytes, header included */
    u32 open;                   /* offset of the newest command, 0 = none */
    u8 req[ICC_I2C_MSG_MAX];
    u8 rsp[ICC_I2C_MSG_MAX];
};

void cq_init(struct icc_i2c_q *q, u8 code);

/* Each appends one operation. Waits and delays run on the EMC. */
void cq_readreg(struct icc_i2c_q *q, u16 addr, u8 count);
void cq_writereg(struct icc_i2c_q *q, u16 addr, u8 data);
void cq_writebits(struct icc_i2c_q *q, u16 addr, u8 data, u8 mask);
void cq_pause(struct icc_i2c_q *q, u16 ms);
void cq_until_set(struct icc_i2c_q *q, u16 addr, u8 mask);
void cq_until_clear(struct icc_i2c_q *q, u16 addr, u8 mask);

/* Reply length, 0 for an empty queue, or ICC_I2C_E_*. */
int cq_exec(struct icc_i2c_q *q, u32 timeout_ms);

/* Read n bytes at addr in a queue of its own; negative ICC_I2C_E_* on error. */
int icc_i2c_read(struct icc_i2c_q *q, u16 addr, u8 *buf, u8 n, u32 timeout_ms);

#endif
