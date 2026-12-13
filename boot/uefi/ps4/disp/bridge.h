/*
 * bridge.h - Panasonic MN86471A / MN864729 DP->HDMI bridge of the PS4,
 * programmed through the EMC I2C command queue (icc_i2c.h). Port of linux
 * drivers/gpu/drm/amd/amdgpu/ps4_bridge.c; the API is declared in disp.h.
 *
 * Variant (as linux): GPU PCI device 0x9920 (CUH-10xx/11xx) -> MN86471A,
 * every other Liverpool/Gladius id -> MN864729. disp_devid is used; if it is
 * 0, bridge_detect() reads 0:1.0, then falls back to the southbridge id
 * (Aeolia 0x9920, Belize 0x9922, Baikal 0x9923) and stores it in disp_devid.
 */
#ifndef DISP_BRIDGE_H
#define DISP_BRIDGE_H

#include "disp.h"

/* Return codes of bridge_detect/pre_enable/enable (one per failing step). */
#define BRIDGE_E_NO_ICC     -1  /* ICC not initialised (icc_init) or gave up */
#define BRIDGE_E_DEVID      -2  /* GPU device id unknown, no variant */
#define BRIDGE_E_PROBE      -3  /* detect: ICC-i2c read of TSYSCTRL (0x7005) failed */
#define BRIDGE_E_NOT_DETECTED -4 /* pre_enable/enable before a successful detect */
#define BRIDGE_E_MODE       -5  /* mode not supported: no/unsupported VIC, interlace,
                                   clock > 297 MHz, 4K VIC not on a Pro (0x9924) */
#define BRIDGE_E_PRE        -6  /* pre-enable queue (InfoFrames off, HDCP reset,
                                   wait AKESTA busy clear) failed */
#define BRIDGE_E_DPSTAT     -7  /* MN86471A: DP status read (0x76e1, 3 bytes) failed */
#define BRIDGE_E_VIDEO_A    -8  /* MN86471A: video/HDMI queue failed */
#define BRIDGE_E_VIDEO_B    -9  /* MN864729: video/HDMI queue failed 3 times */

/* Latest queue result: ICC_I2C_E_* (0 on success) and its EMC status bytes. */
extern int bridge_cq_err;
extern unsigned char bridge_cq_st[2];
/* Audio queues run after video as in linux; failures are not fatal and
 * only recorded here (ICC_I2C_E_*, 0 = ok). Option "bridge_noaudio" skips them. */
extern int bridge_audio_err;
/* MN864729: called after a successful video queue, before the audio queues,
 * where linux retrains the DP link (ps4_bridge_retrain_dp). May be 0. */
extern void (*bridge_retrain_hook)(void);

#endif
