/*
 * icc_i2c.h - I2C command queue of the PS4 EMC, tunnelled through ICC
 * (command 0x10:0), as used by linux drivers/gpu/drm/amd/amdgpu/ps4_bridge.c
 * to program the DP->HDMI bridge. Built on icc_cmd() (icc.c).
 *
 * Request: code(1) length(2, LE, whole request) count(1) + <count> commands,
 * each: major(1) length(1, whole command) minor(1) count(1) + <count> items.
 * Consecutive items of the same kind share one command header.
 * Reply: res1 res2 unk1 unk2 count + data; res1/res2 != 0 is an I2C error;
 * the data of a single read starts at reply offset 8.
 */
#ifndef DISP_ICC_I2C_H
#define DISP_ICC_I2C_H

#include "dint.h"

#define ICC_I2C_SERVICE     0x10
#define ICC_I2C_MAX         0x7e4       /* ICC_MAX_SIZE - ICC_HDR_SIZE */
#define ICC_I2C_READ_DATA   8           /* reply offset of single-read data */
#define ICC_I2C_TIMEOUT_MS  15000       /* linux ICC_TIMEOUT (15 s) */

/* cq_exec() / icc_i2c_read() errors */
#define ICC_I2C_E_ICC       -1  /* ICC down, request busy or reply timeout */
#define ICC_I2C_E_SHORT     -2  /* reply shorter than expected */
#define ICC_I2C_E_STATUS    -3  /* EMC reported an I2C error (q->st[0..1]) */
#define ICC_I2C_E_OVERFLOW  -4  /* queue does not fit one ICC message */

struct icc_i2c_q {
    u8 req[ICC_I2C_MAX];
    u8 reply[ICC_I2C_MAX];
    u8 *p, *cmd;
    int overflow;
    u8 st[2];           /* res1/res2 of this execution, zero without a complete reply header */
};

void cq_init(struct icc_i2c_q *q, u8 code);
void cq_cmd(struct icc_i2c_q *q, u8 major, u8 minor);
void cq_read(struct icc_i2c_q *q, u16 addr, u8 count);
void cq_writereg(struct icc_i2c_q *q, u16 addr, u8 data);
void cq_mask(struct icc_i2c_q *q, u16 addr, u8 value, u8 mask);
void cq_delay(struct icc_i2c_q *q, u16 ms);
void cq_wait_set(struct icc_i2c_q *q, u16 addr, u8 mask);
void cq_wait_clear(struct icc_i2c_q *q, u16 addr, u8 mask);
/* Sends the queue; returns the reply length (>= 5), 0 if empty, or ICC_I2C_E_*. */
int cq_exec(struct icc_i2c_q *q, u32 timeout_ms);

/* One register read (n bytes from addr) as a queue of its own. */
int icc_i2c_read(struct icc_i2c_q *q, u16 addr, u8 *buf, u8 n, u32 timeout_ms);

#endif
