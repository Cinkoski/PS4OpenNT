/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * disp.h - public API of the PS4 bare-metal display module (ps4/disp):
 * Liverpool/Gladius DCE8 scanout + DP link + DP->HDMI bridge (over ICC).
 * Self-contained, no libc; see dint.h for the runtime the host must set up
 * (disp_va, disp_map_limit, disp_cmdline, disp_log_hook).
 */
#ifndef DISP_H
#define DISP_H

/* Timing in the DRM sense: hsync_start, hsync_end are sync start and end,
 * htotal the full line (likewise v*), all counted from the start of active. */
struct disp_mode {
    unsigned int clock;         /* pixel clock, kHz */
    unsigned short hdisplay, hsync_start, hsync_end, htotal;
    unsigned short vdisplay, vsync_start, vsync_end, vtotal;
    unsigned int flags;         /* DISP_MODE_F_* */
    unsigned char vic;          /* CEA-861 VIC (16 = 1080p60, 4 = 720p60), 0 = none */
    unsigned char refresh;      /* Hz, informational */
};

#define DISP_MODE_F_NHSYNC  0x1 /* negative hsync (default positive) */
#define DISP_MODE_F_NVSYNC  0x2
#define DISP_MODE_F_INTERLACE 0x4

extern const struct disp_mode disp_mode_1080p60, disp_mode_720p60;

struct disp_fb {
    unsigned long phys;         /* CPU physical address of the linear surface */
    unsigned long mc;           /* GPU MC address programmed into the CRTC */
    unsigned int width, height;
    unsigned int pitch;         /* bytes per line */
    unsigned int bpp;           /* bits per pixel (32, ARGB8888) */
};

/* Stages reported through disp_stage_hook(stage, err); err 0 = ok. */
enum {
    DS_GPU = 1,     /* GPU register BAR found and answering */
    DS_VBIOS,       /* ATOM VBIOS image found */
    DS_ATOM,        /* interpreter up, firmware/object tables parsed */
    DS_HWINIT,      /* VGA off, PHY init, display engine clock */
    DS_DPCD,        /* DP AUX works, sink capabilities read */
    DS_CRTC,        /* pixel PLL, timing, scanout surface programmed */
    DS_LINK,        /* encoder enabled, DP link trained */
    DS_BRIDGE,      /* DP->HDMI bridge enabled */
    DS_DONE,
};
extern void (*disp_stage_hook)(int stage, int err);
extern int disp_verbose;      /* register snapshots; enabled in standalone diagnostics */

/* Linux boot_params of the payload (RSDP, E820), may be 0. */
extern unsigned char *disp_boot_params;

/* Brings up one output; returns 0 or -DS_* of the fatal stage. On success
 * fb describes a cleared (black) surface already being scanned out. */
int disp_init(struct disp_fb *fb);
int gpu_warm_quiesce(void);

/* ---- DP->HDMI bridge (bridge.c), driven by disp_init() ---- */
#define BRIDGE_MN86471A 1       /* CUH-10xx/11xx (Aeolia) */
#define BRIDGE_MN864729 2       /* CUH-12xx and later (Belize/Baikal) */

/* GPU PCI device id (0x9920/0x9922/0x9923/0x9924), set by disp_init() before
 * any bridge_* call (PCI if visible, else "devid=" option, else 0x9923). */
extern unsigned int disp_devid;

/* disp_init() order: bridge_detect, bridge_pre_enable, encoder enable + DP
 * link training, bridge_enable, then DP retrain (not on 0x9924). */
int bridge_detect(void);                            /* BRIDGE_* or <0 */
int bridge_pre_enable(const struct disp_mode *m);   /* before DP link training */
int bridge_enable(const struct disp_mode *m);       /* after DP link training */
void bridge_disable(void);
void bridge_reset_state(void);                      /* forget "enabled" from an earlier run */
int bridge_force_reset(void);                       /* mute + InfoFrames off + TSRST all */
int bridge_unmute(void);                            /* VMUTECNT = LINEWIDTH_90, unmuted */
void bridge_dump(const char *tag);                  /* DP RX / HDMI TX state registers */

#endif
