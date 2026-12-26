/*
 * SPDX-License-Identifier: MIT AND HPND-sell-variant
 *
 * Copyright 2007-8 Advanced Micro Devices, Inc.
 * Copyright 2008 Red Hat Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 *
 * Portions from drm_dp_helper.c:
 * Copyright 2009 Keith Packard
 *
 * Permission to use, copy, modify, distribute, and sell this software and its
 * documentation for any purpose is hereby granted without fee, provided that
 * the above copyright notice appear in all copies and that both that copyright
 * notice and this permission notice appear in supporting documentation, and
 * that the name of the copyright holders not be used in advertising or
 * publicity pertaining to distribution of the software without specific,
 * written prior permission.  The copyright holders make no representations
 * about the suitability of this software for any purpose.  It is provided "as
 * is" without express or implied warranty.
 *
 * THE COPYRIGHT HOLDERS DISCLAIM ALL WARRANTIES WITH REGARD TO THIS SOFTWARE,
 * INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO
 * EVENT SHALL THE COPYRIGHT HOLDERS BE LIABLE FOR ANY SPECIAL, INDIRECT OR
 * CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE,
 * DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER
 * TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE
 * OF THIS SOFTWARE.
 */
/*
 * dp.c - DisplayPort AUX + link training through ATOM tables
 * (atombios_dp.c, drm_dp_helper.c).
 */
#include "dpriv.h"

#define AUX_NATIVE_WRITE 0x8
#define AUX_NATIVE_READ  0x9
#define AUX_REPLY_DEFER  0x2
#define AUX_RETRIES      32

static int aux_xfer(int req, u32 addr, u8 *buf, int len)
{
    u8 tx[20], ack = 0;
    int r = -5;
    tx[0] = addr & 0xff;
    tx[1] = (addr >> 8) & 0xff;
    tx[2] = (u8)(req << 4 | ((addr >> 16) & 0xf));
    tx[3] = (u8)(len - 1);
    for (int tries = 0; tries < AUX_RETRIES; tries++) {
        if (req == AUX_NATIVE_WRITE) {
            tx[3] = (u8)((len - 1) | (4 + len) << 4);
            d_memcpy(tx + 4, buf, len);
            r = atom_aux(tx, 4 + len, NULL, 0, &ack);
        } else {
            tx[3] = (u8)((len - 1) | 4 << 4);
            r = atom_aux(tx, 4, buf, len, &ack);
        }
        if (r >= 0) {
            int reply = (ack >> 4) & 3;
            if (reply == 0)
                return req == AUX_NATIVE_WRITE ? len : r;
            if (reply != AUX_REPLY_DEFER)
                return -5;
        }
        d_udelay(500);
    }
    return r < 0 ? r : -16;
}

int dp_aux_read(u32 addr, u8 *buf, int len)
{
    int done = 0;
    while (done < len) {
        int n = len - done > 16 ? 16 : len - done;
        int r = aux_xfer(AUX_NATIVE_READ, addr + done, buf + done, n);
        if (r <= 0)
            return r < 0 ? r : -5;
        done += r;
    }
    return done;
}

int dp_aux_write(u32 addr, const u8 *buf, int len)
{
    u8 tmp[16];
    int done = 0;
    while (done < len) {
        int n = len - done > 16 ? 16 : len - done;
        d_memcpy(tmp, buf + done, n);
        int r = aux_xfer(AUX_NATIVE_WRITE, addr + done, tmp, n);
        if (r < 0)
            return r;
        done += n;
    }
    return done;
}

static int wr1(u32 addr, u8 v)
{
    return dp_aux_write(addr, &v, 1);
}

int dp_get_dpcd(void)
{
    d_memset(dsp.dpcd, 0, sizeof(dsp.dpcd));
    int r = dp_aux_read(0, dsp.dpcd, 15);
    dsp.dpcd_ok = r == 15 && dsp.dpcd[0] != 0;
    dprintf("disp: DPCD r=%d: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
            r, dsp.dpcd[0], dsp.dpcd[1], dsp.dpcd[2], dsp.dpcd[3], dsp.dpcd[4], dsp.dpcd[5],
            dsp.dpcd[6], dsp.dpcd[7], dsp.dpcd[8], dsp.dpcd[9], dsp.dpcd[10], dsp.dpcd[11],
            dsp.dpcd[12], dsp.dpcd[13], dsp.dpcd[14]);
    return dsp.dpcd_ok ? 0 : -1;
}

/* amdgpu_atombios_dp_get_dp_link_config; Liverpool uses 4 lanes minimum. */
void dp_link_config(void)
{
    static const u32 rates[] = { 162000, 270000, 540000 };
    u32 max_lanes = 4, max_rate = 270000;
    u64 v;
    if (dsp.dpcd_ok) {
        max_lanes = dsp.dpcd[2] & 0x1f;
        if (!max_lanes || max_lanes > 4)
            max_lanes = 4;
        max_rate = dsp.dpcd[1] == 0x14 ? 540000 : dsp.dpcd[1] == 0x0a ? 270000 : 162000;
    }
    dsp.lanes = 4;
    dsp.dp_clock = 162000;
    for (u32 i = 0; i < ARRAY_SIZE(rates) && rates[i] <= max_rate; i++) {
        if ((u64)rates[i] * max_lanes * 8 / 24 >= dsp.mode->clock) {
            dsp.dp_clock = rates[i];
            break;
        }
    }
    if (max_lanes < 4)
        dsp.lanes = max_lanes;
    if (d_opt_num("lanes", &v) && (v == 1 || v == 2 || v == 4))
        dsp.lanes = (u32)v;
    if (d_opt_num("rate", &v) && (v == 162000 || v == 270000 || v == 540000))
        dsp.dp_clock = (u32)v;
    dprintf("disp: DP link %u lanes x %u kHz (sink max %u x %u)\n", dsp.lanes, dsp.dp_clock,
            max_lanes, max_rate);
}

int dp_set_rx_power(int d0)
{
    if (!dsp.dpcd_ok || dsp.dpcd[0] < 0x11)
        return 0;
    int r = wr1(0x600, d0 ? 1 : 2);
    d_udelay(2000);
    return r;
}

void (*dp_tp1_hook)(void);

static void set_tp(int tp)
{
    atom_dig_encoder(ATOM_ENCODER_CMD_DP_LINK_TRAINING_PATTERN1 + tp - 1, 0);
    /* tpreg: also force DP_DPHY_TRAINING_PATTERN_SEL (0 = TP1 .. 2 = TP3) */
    if (tp && d_opt("tpreg", NULL) && dsp.mmio)
        dreg_wr(0x1cd1 + dce8_dig_off(), (u32)(tp - 1));
    wr1(0x102, (u8)tp);
}

static void dump_dpcd_rx(const char *tag)
{
    u8 c[4] = { 0 }, s[8] = { 0 }, p = 0;
    int r1 = dp_aux_read(0x100, c, 4), r2 = dp_aux_read(0x200, s, 8);
    dp_aux_read(0x600, &p, 1);
    dprintf("disp: [%s] DPCD 100: %02x %02x %02x %02x (r=%d) 200: %02x %02x %02x %02x %02x %02x %02x %02x "
            "(r=%d) 600: %02x\n", tag, c[0], c[1], c[2], c[3], r1, s[0], s[1], s[2], s[3], s[4], s[5], s[6],
            s[7], r2, p);
}

/* Proof that the sink locked: DPCD 0x202..0x204 shows CR+EQ+symbol lock on
 * every lane and interlane alignment.  Returns 0 only with that proof. */
int dp_verify(const char *tag)
{
    u8 s[8] = { 0 };
    int r = dp_aux_read(0x200, s, 8), ok = r == 8 && (s[4] & 1);
    for (u32 i = 0; ok && i < dsp.lanes; i++)
        if (((s[2 + (i >> 1)] >> ((i & 1) * 4)) & 7) != 7)
            ok = 0;
    dprintf("disp: [%s] link verify %s: DPCD 200: %02x %02x %02x %02x %02x %02x %02x %02x (r=%d, %u lanes)\n",
            tag, ok ? "OK" : "FAIL", s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7], r, dsp.lanes);
    return ok ? 0 : -1;
}

static void update_vs_emph(void)
{
    atom_dig_transmitter(ATOM_TRANSMITTER_ACTION_SETUP_VSEMPH, 0, dsp.train_set[0]);
    dp_aux_write(0x103, dsp.train_set, dsp.lanes);
}

static int read_status(void)
{
    return dp_aux_read(0x202, dsp.link_status, 6) == 6 ? 0 : -1;
}

static u8 lane_st(u32 i)
{
    return (dsp.link_status[i >> 1] >> ((i & 1) * 4)) & 0xf;
}

static int cr_ok(void)
{
    for (u32 i = 0; i < dsp.lanes; i++)
        if (!(lane_st(i) & 1))
            return 0;
    return 1;
}

static int eq_ok(void)
{
    if (!(dsp.link_status[2] & 1))
        return 0;
    for (u32 i = 0; i < dsp.lanes; i++)
        if ((lane_st(i) & 7) != 7)
            return 0;
    return 1;
}

static void adjust_train(void)
{
    u8 v = 0, p = 0;
    for (u32 i = 0; i < dsp.lanes; i++) {
        u8 a = (dsp.link_status[4 + (i >> 1)] >> ((i & 1) * 4)) & 0xf;
        u8 tv = a & 3, tp = (a & 0xc) << 1;
        if (tv > v)
            v = tv;
        if (tp > p)
            p = tp;
    }
    if (v >= 3)
        v |= 4;
    if (p >= 0x18)
        p |= 0x20;
    for (u32 i = 0; i < 4; i++)
        dsp.train_set[i] = v | p;
}

static void cr_delay(void)
{
    u8 i = dsp.dpcd[0x0e] & 0x7f;
    if (i)
        d_mdelay(4 * i);
    else
        d_udelay(100);
}

static void eq_delay(void)
{
    u8 i = dsp.dpcd[0x0e] & 0x7f;
    if (i)
        d_mdelay(4 * i);
    else
        d_udelay(400);
}

static int train_cr(void)
{
    u8 voltage = 0xff;
    int tries = 0;
    u64 vs;
    set_tp(1);
    d_memset(dsp.train_set, 0, sizeof(dsp.train_set));
    if (d_opt_num("vs", &vs) && vs <= 3)
        d_memset(dsp.train_set, (int)(vs | (vs == 3 ? 4 : 0)), sizeof(dsp.train_set));
    update_vs_emph();
    d_udelay(400);
    if (disp_verbose)
        dump_dpcd_rx("TP1");
    if (dp_tp1_hook)
        dp_tp1_hook();
    for (int loop = 0; loop < 64; loop++) {
        cr_delay();
        if (read_status()) {
            dlog("disp: DP link status read failed (CR)\n");
            return -1;
        }
        if (cr_ok()) {
            dprintf("disp: DP clock recovery ok, vs %02x\n", dsp.train_set[0]);
            return 0;
        }
        u32 i;
        for (i = 0; i < dsp.lanes; i++)
            if (!(dsp.train_set[i] & 4))
                break;
        if (i == dsp.lanes) {
            dlog("disp: DP CR: max voltage reached\n");
            return -1;
        }
        if ((dsp.train_set[0] & 3) == voltage) {
            if (++tries == 5) {
                dlog("disp: DP CR: same voltage 5x\n");
                return -1;
            }
        } else
            tries = 0;
        voltage = dsp.train_set[0] & 3;
        adjust_train();
        update_vs_emph();
    }
    return -1;
}

static int train_ce(void)
{
    int tp3 = dsp.dpcd_ok && (dsp.dpcd[2] & 0x40) && !d_opt("notp3", NULL);
    set_tp(tp3 ? 3 : 2);
    for (int tries = 0; tries <= 5; tries++) {
        eq_delay();
        if (read_status()) {
            dlog("disp: DP link status read failed (EQ)\n");
            return -1;
        }
        if (eq_ok()) {
            dprintf("disp: DP channel eq ok, vs %02x\n", dsp.train_set[0]);
            return 0;
        }
        adjust_train();
        update_vs_emph();
    }
    dprintf("disp: DP channel eq failed: %02x %02x %02x %02x %02x %02x\n",
            dsp.link_status[0], dsp.link_status[1], dsp.link_status[2], dsp.link_status[3],
            dsp.link_status[4], dsp.link_status[5]);
    return -1;
}

/* amdgpu_atombios_dp_link_train; returns 0 when both phases passed. */
int dp_link_train(void)
{
    int r = -1;
    dsp.train_ok = 0;
    if (d_opt("skiptrain", NULL)) {
        dlog("disp: DP training skipped (skiptrain)\n");
        atom_dig_encoder(ATOM_ENCODER_CMD_DP_LINK_TRAINING_START, 0);
        set_tp(1);
        d_mdelay(1);
        set_tp(2);
        d_mdelay(1);
        goto done;
    }
    dp_set_rx_power(1);
    wr1(0x107, dsp.dpcd_ok && (dsp.dpcd[3] & 1) ? 0x10 : 0);
    wr1(0x101, (u8)(dsp.lanes | (dsp.dpcd_ok ? dsp.dpcd[2] & 0x80 : 0x80)));
    wr1(0x100, (u8)(dsp.dp_clock / 27000));
    atom_dig_encoder(ATOM_ENCODER_CMD_DP_LINK_TRAINING_START, 0);
    wr1(0x102, 0);
    r = train_cr();
    if (!r)
        r = train_ce();
    if (r && d_opt("skipstatus", NULL)) {
        dlog("disp: DP training result ignored (skipstatus); link verified after bridge enable\n");
        r = 0;
    }
done:
    d_udelay(400);
    wr1(0x102, 0);
    atom_dig_encoder(ATOM_ENCODER_CMD_DP_LINK_TRAINING_COMPLETE, 0);
    dsp.train_ok = !r;
    return r;
}
