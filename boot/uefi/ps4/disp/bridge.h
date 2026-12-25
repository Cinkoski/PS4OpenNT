/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * bridge.h - results and shared state of the DP->HDMI bridge driver. The
 * functions are declared in disp.h.
 */
#ifndef DISP_BRIDGE_H
#define DISP_BRIDGE_H

#include "disp.h"

#define BRIDGE_E_NO_ICC         (-1)    /* ICC is not working */
#define BRIDGE_E_DEVID          (-2)    /* GPU id unknown, no chip variant */
#define BRIDGE_E_PROBE          (-3)    /* probe read failed */
#define BRIDGE_E_NOT_DETECTED   (-4)    /* no successful bridge_detect() yet */
#define BRIDGE_E_MODE           (-5)    /* no mode, or an unsupported one */
#define BRIDGE_E_PRE            (-6)    /* pre-enable or force-reset failed */
#define BRIDGE_E_DPSTAT         (-7)    /* MN86471A: DP status read failed */
#define BRIDGE_E_VIDEO_A        (-8)    /* MN86471A: video setup failed */
#define BRIDGE_E_VIDEO_B        (-9)    /* MN864729: video failed; both: unmute */

/* Result of the latest tracked transaction: ICC_I2C_E_* or 0, status bytes. */
extern int bridge_cq_err;
extern unsigned char bridge_cq_st[2];

/* Audio setup error of the latest bridge_enable(), never fatal. */
extern int bridge_audio_err;

/* MN864729: called once between video and audio setup, may be 0. */
extern void (*bridge_retrain_hook)(void);

#endif
