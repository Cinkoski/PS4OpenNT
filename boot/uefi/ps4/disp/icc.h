/*
 * icc.h - minimal polled ICC (EMC mailbox) client of the PS4 southbridge,
 * bare metal, no IRQs. See icc.c.
 */
#ifndef DISP_ICC_H
#define DISP_ICC_H

#include "dint.h"

#define ICC_MAX_SIZE     0x7f0
#define ICC_HDR_SIZE     12
#define BUF_FULL         0x7f0
#define BUF_EMPTY        0x7f4

struct icc_state {
    u64 regs, spm;      /* physical */
    u64 va;             /* added to physical addresses: 0 (identity) or an UC alias */
    int found, ok, fails, busy;
    u16 cookie;
};
extern struct icc_state icc;

extern const u8 led_off[35], led_blue[35], led_white[35], led_orange[35];

/* Returns the reply payload length or -1. len <= ICC_MAX_SIZE - ICC_HDR_SIZE. */
int icc_cmd(u8 major, u16 minor, const void *data, u32 len, void *reply, u32 rlen, u32 timeout_ms);
int icc_led(const u8 *p);
int icc_beep(void);
/* Find the mailbox (needs it mapped below limit at va + phys), query, LED blue. */
int icc_init(u64 limit, u64 va);

#endif
