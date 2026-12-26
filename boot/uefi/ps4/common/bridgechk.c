/* SPDX-License-Identifier: GPL-3.0-or-later */
/* bridgechk.c - DP->HDMI bridge over ICC-i2c, read-only, see checks.h */
#include "checks.h"
#include "../disp/icc.h"
#include "../disp/icc_i2c.h"
#include "../disp/bridge.h"

#define READ_TIMEOUT_MS 5000

static struct icc_i2c_q q;

int chk_bridge_rd(u16 reg, u8 *v)
{
    int r;

    *v = 0;
    if (!icc.ok)
        return ICC_I2C_E_ICC;
    r = icc_i2c_read(&q, reg, v, 1, READ_TIMEOUT_MS);
    return r < 0 ? r : 0;
}

int chk_bridge_wr(u16 reg, u8 v)
{
    if (!icc.ok)
        return ICC_I2C_E_ICC;
    cq_init(&q, 4);
    cq_writereg(&q, reg, v);
    return cq_exec(&q, READ_TIMEOUT_MS);
}

int chk_bridge(void)
{
    static const struct {
        u16 reg;
        const char *name;
        int which;      /* 0 both, 1 MN86471A, 2 MN864729 */
    } regs[] = {
        { 0x7005, "TSYSCTRL", 0 }, { 0x7006, "TSRST", 0 }, { 0x7203, "INFENA", 0 },
        { 0x705f, "VMUTECNT", 0 }, { 0x7a84, "AKESTA", 0 }, { 0x7a8b, "HDCPEN", 0 },
        { 0x7096, "0x7096", 1 }, { 0x76e1, "DPSTAT", 1 },
        { 0x10f6, "0x10f6", 2 }, { 0x60f9, "0x60f9", 2 },
    };
    char out[120];
    u32 o = 0;
    int det, bad = 0, n = 0, which;

    if (!icc.ok) {
        rep_check("BRIDGE-DETECT", 0, "ICC not working, bridge not reachable");
        return BRIDGE_E_NO_ICC;
    }
    det = bridge_detect();
    rep_check("BRIDGE-DETECT", det > 0, "%s, GPU devid %#x, err %d, i2c err %d st %02x %02x",
              det == BRIDGE_MN86471A ? "MN86471A" : det == BRIDGE_MN864729 ? "MN864729" : "not found",
              disp_devid, det < 0 ? det : 0, bridge_cq_err, bridge_cq_st[0], bridge_cq_st[1]);
    which = det == BRIDGE_MN86471A || disp_devid == 0x9920 ? 1 : 2;
    out[0] = 0;
    for (u32 i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
        u8 v;
        int r;
        if (regs[i].which && regs[i].which != which)
            continue;
        r = icc_i2c_read(&q, regs[i].reg, &v, 1, READ_TIMEOUT_MS);
        n++;
        if (r < 0) {
            bad++;
            dprintf("  bridge %-8s (%#06x): read error %d st %02x %02x\n", regs[i].name, regs[i].reg, r,
                    q.st[0], q.st[1]);
            o += d_snprintf(out + o, sizeof(out) - o, "%s=err%d ", regs[i].name, r);
        } else {
            dprintf("  bridge %-8s (%#06x) = %#04x\n", regs[i].name, regs[i].reg, v);
            o += d_snprintf(out + o, sizeof(out) - o, "%s=%02x ", regs[i].name, v);
        }
        if (!icc.ok)
            break;
    }
    rep_check("BRIDGE-REGS", !bad, "%d/%d read: %s", n - bad, n, out);
    return det;
}
