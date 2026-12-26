/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: ps4/disp/util.c
#include "shim.h"
#define dprintf disp_dprintf_unused
#include "ps4/disp/icc.c"
#undef dprintf

void disp_dprintf_unused(const char *fmt, ...)
{
    (void)fmt;
}

static void check_reply_checksum(void)
{
    u8 reply[0x20] = {0};
    u16 checksum;

    reply[0] = 0x42;
    reply[1] = 0x10;
    reply[3] = 0x40;
    reply[8] = sizeof(reply);
    checksum = icc_checksum(reply, sizeof(reply));
    reply[10] = (u8)checksum;
    reply[11] = (u8)(checksum >> 8);
    CHECK_EQ(icc_checksum(reply, sizeof(reply)), checksum);

    reply[ICC_HDR_SIZE] ^= 1;
    CHECK(icc_checksum(reply, sizeof(reply)) != checksum);
}

static void check_request(u32 payload_len, u32 header_len, u32 written_len)
{
    u32 spm[0x1000 / sizeof(u32)], regs[0x818 / sizeof(u32)] = {0};
    u8 payload[ICC_MAX_SIZE - ICC_HDR_SIZE];
    const u8 *request = (const u8 *)spm;
    u16 checksum = 0;

    memset(spm, 0xa5, sizeof(spm));
    memset(payload, 0x5a, sizeof(payload));
    spm[BUF_EMPTY / sizeof(u32)] = 1;
    spm[BUF_FULL / sizeof(u32)] = 0;
    spm[(0x800 + BUF_FULL) / sizeof(u32)] = 0;
    icc = (struct icc_state){
        .regs = (u64)(uintptr_t)regs,
        .spm = (u64)(uintptr_t)spm,
        .ok = 1
    };

    /* No EMC response: the single posted request stays in the mock mailbox. */
    CHECK_EQ(icc_cmd(0x10, 0, payload, payload_len, NULL, 0, 0), -1);
    CHECK_EQ(spm[BUF_FULL / sizeof(u32)], 1);
    CHECK_EQ(request[8] | (request[9] << 8), header_len);
    CHECK(memcmp(request + ICC_HDR_SIZE, payload, payload_len) == 0);
    for (u32 i = ICC_HDR_SIZE + payload_len; i < written_len; ++i)
        CHECK_EQ(request[i], 0);
    if (written_len < BUF_FULL)
        CHECK_EQ(request[written_len], 0xa5);

    for (u32 i = 0; i < header_len; ++i)
        if (i != 10 && i != 11)
            checksum += request[i];
    CHECK_EQ(request[10] | (request[11] << 8), checksum);
}

int main(void)
{
    /* MN864729 audio queues 0, 1a, and 1b/1c, then the short and max cases. */
    check_request(64, 76, 76);
    check_request(71, 83, 84);
    check_request(29, 41, 44);
    check_request(0, 32, 32);
    check_request(ICC_MAX_SIZE - ICC_HDR_SIZE, ICC_MAX_SIZE, ICC_MAX_SIZE);
    check_reply_checksum();
    return unit_report();
}
