/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: ps4/disp/dce8.c ps4/disp/gpu.c ps4/disp/util.c ps4/disp/bridge.c ps4/disp/icc_i2c.c -Wl,--wrap=d_pci_rd -Wl,--wrap=d_pci_wr
/*
 * Host unit tests for PS4 DCE8 multi-pipe blender / secondary-pipe cleanup,
 * GPU engine quiesce defaults/opt-outs, VRAM scanout offset clamping, and
 * PS4 UART <=64-char diagnostic line lengths.
 */
#include "shim.h"
/* Avoid host libc clashes with freestanding names inside dpriv.h/atom_compat.h. */
#define dprintf disp_dprintf_unused
#define strncmp disp_strncmp_unused
#define strnlen disp_strnlen_unused
#include "ps4/disp/dpriv.h"
#include "ps4/disp/bridge.h"
#include "ps4/disp/icc.h"
#include "ps4/disp/icc_i2c.h"
#undef dprintf
#undef strncmp
#undef strnlen

unsigned int disp_devid;
unsigned char *disp_boot_params;
struct icc_state icc;
static unsigned icc_calls, icc_error_call;

int icc_cmd(u8 major, u16 minor, const void *data, u32 len, void *reply, u32 rlen, u32 timeout_ms)
{
    static const u8 error_reply[20] = { 0x05, 0x10, 0x12, 0x34, 0x02 };
    u32 n = MIN(rlen, sizeof(error_reply));

    (void)major; (void)minor; (void)data; (void)len; (void)timeout_ms;
    if (++icc_calls == icc_error_call)
        memcpy(reply, error_reply, n);
    else
        memset(reply, 0, n);
    return (int)n;
}

/* Mock 256 KiB Liverpool MMIO register space (65536 DWORD registers). */
static u32 mock_mmio[0x10000];
static char disp_out[16384];
static size_t disp_out_len;

u32 __wrap_d_pci_rd(u32 bus, u32 dev, u32 fn, u32 reg)
{
    if (bus == 0 && dev == 1 && fn == 0) {
        switch (reg) {
        case 0: return 0x99231002;
        case 4: return 2;
        case 8: return 0x03000000;
        case 0x24: return 0x100000;
        }
    }
    return ~0U;
}

void __wrap_d_pci_wr(u32 bus, u32 dev, u32 fn, u32 reg, u32 val)
{
    (void)bus;
    (void)dev;
    (void)fn;
    (void)reg;
    (void)val;
    CHECK(0);
}

static void capture_log(const char *s)
{
    size_t n = strlen(s);
    if (disp_out_len + n < sizeof(disp_out)) {
        memcpy(disp_out + disp_out_len, s, n);
        disp_out_len += n;
        disp_out[disp_out_len] = 0;
    }
}

static void reset_hw(const char *cmdline)
{
    memset(mock_mmio, 0, sizeof(mock_mmio));
    memset(&dsp, 0, sizeof(dsp));
    disp_out_len = 0;
    disp_out[0] = 0;
    disp_log_hook = capture_log;
    disp_cmdline = cmdline;
    /* Keep dsp.mmio non-zero while resolving d_phys(dsp.mmio + reg*4) into mock_mmio. */
    dsp.mmio = 0x100000UL;
    disp_va = (u64)(uintptr_t)mock_mmio - dsp.mmio;
    disp_map_limit = ~0UL;
    dsp.crtc = 0;
}

static void check_uart_line_lengths(const char *ctx)
{
    const char *p = disp_out;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 63) {
            fprintf(stderr, "%s: UART line >63 chars (%zu): '%.*s'\n", ctx, len, (int)len, p);
            CHECK(len <= 63);
        }
        p = nl ? nl + 1 : p + len;
    }
}

/* Populate realistic PS4 Slim CUH-2216A Orbis handoff state (from teraterm.log). */
static void load_orbis_pipes(void)
{
    static const u32 offs[6] = { 0x0, 0x300, 0x2600, 0x2900, 0x2c00, 0x2f00 };

    /* Pipe 0: active CRTC0 with BLND0 in BLND_MODE=2 (blending) + CUR2 + SM set. */
    mock_mmio[0x1b9c + offs[0]] = 0x00411311U; /* CRTC_CONTROL */
    mock_mmio[0x1a00 + offs[0]] = 1U;          /* GRPH_ENABLE */
    mock_mmio[0x1a01 + offs[0]] = 0x8a10800aU; /* GRPH_CONTROL */
    mock_mmio[0x1a11 + offs[0]] = 0x10100000U; /* GRPH_UPDATE (must stay untouched) */
    mock_mmio[0x1a1c + offs[0]] = 1U;          /* OVL_ENABLE */
    mock_mmio[0x1a27 + offs[0]] = 0x11111111U; /* OVL_UPDATE (must stay untouched) */
    mock_mmio[0x1a66 + offs[0]] = 0x04000311U; /* CUR_CONTROL */
    mock_mmio[0x1a6f + offs[0]] = 0x00000001U; /* CUR2_CONTROL */
    mock_mmio[0x1b6d + offs[0]] = 0x00020200U; /* BLND_CONTROL: BLND_MODE=2 (BLENDING) */
    mock_mmio[0x1b6e + offs[0]] = 0x00000001U; /* BLND_SM_CONTROL2 */
    mock_mmio[0x1b70 + offs[0]] = 0x22222222U; /* BLND_UPDATE (must stay untouched) */
    mock_mmio[0x1bae + offs[0]] = 0x00000001U; /* CRTC_STEREO_CONTROL */

    /* Pipe 1: CRTC1 off, but DCP1 powered with GRPH_ENABLE=1 scanning low RAM 0x05c80001! */
    mock_mmio[0x1b9c + offs[1]] = 0x00400310U; /* CRTC_CONTROL */
    mock_mmio[0x1a00 + offs[1]] = 1U;          /* GRPH_ENABLE */
    mock_mmio[0x1a01 + offs[1]] = 0x8c14600eU; /* GRPH_CONTROL */
    mock_mmio[0x1a04 + offs[1]] = 0x05c80001U; /* GRPH_PRIMARY_SURFACE_ADDRESS */
    mock_mmio[0x1a06 + offs[1]] = 320U;        /* GRPH_PITCH */
    mock_mmio[0x1a11 + offs[1]] = 0x10100000U; /* GRPH_UPDATE */
    mock_mmio[0x1a66 + offs[1]] = 0x04000310U; /* CUR_CONTROL */
    mock_mmio[0x1a6f + offs[1]] = 0x00000001U; /* CUR2_CONTROL */
    mock_mmio[0x1b6d + offs[1]] = 0x00020100U; /* BLND_CONTROL */

    /* Pipes 2..5: power-gated (control regs = 0); plant sentinels in BLND/UPDATE to prove zero writes. */
    for (int i = 2; i < 6; i++) {
        mock_mmio[0x1b6d + offs[i]] = 0xdead0200U;
        mock_mmio[0x1a11 + offs[i]] = 0xdead1111U;
        mock_mmio[0x1a27 + offs[i]] = 0xdead2222U;
    }
}

static void test_dce8_planes_off_default(void)
{
    static const u32 offs[6] = { 0x0, 0x300, 0x2600, 0x2900, 0x2c00, 0x2f00 };

    reset_hw("amdgpu.dc=0 console=tty0");
    load_orbis_pipes();

    dce8_pipes_dump("orbis");
    dce8_planes_off();

    /* Active pipe 0: GRPH stays enabled; BLND switched to single-pipe; OVL/CUR/CUR2/SM off. */
    CHECK_EQ(mock_mmio[0x1a00 + offs[0]], 1U);
    CHECK_EQ(mock_mmio[0x1a1c + offs[0]], 0U);
    CHECK_EQ(mock_mmio[0x1a66 + offs[0]], 0U);
    CHECK_EQ(mock_mmio[0x1a6f + offs[0]], 0U);
    CHECK_EQ(mock_mmio[0x1b6d + offs[0]], 0x00020000U);
    CHECK_EQ(mock_mmio[0x1b6e + offs[0]], 0U);
    /* *_UPDATE registers must NEVER be written. */
    CHECK_EQ(mock_mmio[0x1a11 + offs[0]], 0x10100000U);
    CHECK_EQ(mock_mmio[0x1a27 + offs[0]], 0x11111111U);
    CHECK_EQ(mock_mmio[0x1b70 + offs[0]], 0x22222222U);

    /* Non-active powered pipe 1: GRPH disabled along with CUR/CUR2/BLND. */
    CHECK_EQ(mock_mmio[0x1a00 + offs[1]], 0U);
    CHECK_EQ(mock_mmio[0x1a66 + offs[1]], 0U);
    CHECK_EQ(mock_mmio[0x1a6f + offs[1]], 0U);
    CHECK_EQ(mock_mmio[0x1b6d + offs[1]], 0x00020000U);
    CHECK_EQ(mock_mmio[0x1a11 + offs[1]], 0x10100000U);

    /* Power-gated pipes 2..5: completely untouched (sentinels preserved). */
    for (int i = 2; i < 6; i++) {
        CHECK_EQ(mock_mmio[0x1b6d + offs[i]], 0xdead0200U);
        CHECK_EQ(mock_mmio[0x1a11 + offs[i]], 0xdead1111U);
        CHECK_EQ(mock_mmio[0x1a27 + offs[i]], 0xdead2222U);
    }

    check_uart_line_lengths("dce8_planes_off_default");
}

static void test_dce8_keepplanes_optout(void)
{
    reset_hw("keepplanes");
    load_orbis_pipes();

    dce8_planes_off();
    CHECK_EQ(mock_mmio[0x1b6d], 0x00020200U);
    CHECK_EQ(mock_mmio[0x1a00 + 0x300], 1U);

    /* dce8_cursor_off still clears primary CUR_CONTROL, leaves CUR2 when keepplanes is set. */
    dce8_cursor_off();
    CHECK_EQ(mock_mmio[0x1a66], 0U);
    CHECK_EQ(mock_mmio[0x1a6f], 1U);
}

static void test_dce8_set_base_and_cursor_off(void)
{
    static const struct disp_mode m1080 = { .hdisplay = 1920, .vdisplay = 1080 };

    reset_hw("");
    load_orbis_pipes();
    dsp.mode = &m1080;
    dsp.fb_mc = 0xf10000000UL;
    dsp.pitch_px = 1920;

    dce8_set_base();
    dce8_cursor_off();

    CHECK_EQ(mock_mmio[0x1a07], 0xfU);
    CHECK_EQ(mock_mmio[0x1a04], 0x10000000U);
    CHECK_EQ(mock_mmio[0x1a00], 1U);
    CHECK_EQ(mock_mmio[0x1b6d], 0x00020000U);
    CHECK_EQ(mock_mmio[0x1b6e], 0U);
    CHECK_EQ(mock_mmio[0x1a1c], 0U);
    CHECK_EQ(mock_mmio[0x1bae], 0U);
    CHECK_EQ(mock_mmio[0x1a66], 0U);
    CHECK_EQ(mock_mmio[0x1a6f], 0U);
    CHECK_EQ(mock_mmio[0x1a11], 0x10100000U);
}

static void load_orbis_engines(void)
{
    mock_mmio[0x21b6] = 0x15000000U; /* CP_ME_CNTL (already halted) */
    mock_mmio[0x208d] = 0x50000000U; /* CP_MEC_CNTL (already halted) */
    mock_mmio[0x30c0] = 0x00000001U; /* RLC_CNTL (enabled -> must stop) */
    mock_mmio[0x3480] = 0x00000019U; /* SDMA0_GFX_RB_CNTL */
    mock_mmio[0x3412] = 0x00000001U; /* SDMA0_F32_CNTL */
    mock_mmio[0x3680] = 0x00000019U; /* SDMA1_GFX_RB_CNTL */
    mock_mmio[0x3612] = 0x00000000U; /* SDMA1_F32_CNTL (running -> must halt) */
    mock_mmio[0x0f80] = 0x000001ddU; /* IH_RB_CNTL (RB + WPTR writeback on) */
    mock_mmio[0x0f86] = 0x01080011U; /* IH_CNTL (ENABLE_INTR on) */
    mock_mmio[0x0b00] = 0x04000000U; /* HDP_HOST_PATH_CNTL */
    mock_mmio[0x0b01] = 0x0f000000U; /* HDP_NONSURFACE_BASE */
    /* UVD/VCE sentinels (must NOT be touched unless "mmhalt") */
    mock_mmio[0x3d98] = 1U << 9;     /* UVD_VCPU_CNTL: CLK_EN */
    mock_mmio[0x3da9] = 0xcafebabeU; /* UVD_RBC_RB_CNTL */
    mock_mmio[0x8005] = 1U;          /* VCE_VCPU_CNTL: CLK_EN */
}

static void test_gpu_quiesce_modes(void)
{
    /* 1. Default: halts SDMA RB/F32, RLC, IH RB/WPTR/INT; leaves UVD/VCE untouched. */
    reset_hw("amdgpu.dc=0");
    load_orbis_engines();
    gpu_engines_dump("orbis");
    gpu_quiesce();

    CHECK_EQ(mock_mmio[0x30c0], 0U);
    CHECK_EQ(mock_mmio[0x3480], 0x00000018U);
    CHECK_EQ(mock_mmio[0x3680], 0x00000018U);
    CHECK_EQ(mock_mmio[0x3612], 1U);
    CHECK_EQ(mock_mmio[0x0f80], 0x000000dcU);
    CHECK_EQ(mock_mmio[0x0f86], 0x01080010U);
    CHECK_EQ(mock_mmio[0x3da9], 0xcafebabeU);
    CHECK_EQ(mock_mmio[0x8005], 1U);
    check_uart_line_lengths("gpu_quiesce_default");

    /* 2. Opt-out "nogpuhalt": leaves every engine untouched. */
    reset_hw("nogpuhalt");
    load_orbis_engines();
    gpu_quiesce();

    CHECK_EQ(mock_mmio[0x30c0], 1U);
    CHECK_EQ(mock_mmio[0x3480], 0x00000019U);
    CHECK_EQ(mock_mmio[0x0f80], 0x000001ddU);
    CHECK_EQ(mock_mmio[0x0f86], 0x01080011U);

    /* 3. Opt-in "mmhalt": also halts active UVD and VCE. */
    reset_hw("mmhalt");
    load_orbis_engines();
    gpu_quiesce();

    CHECK_EQ(mock_mmio[0x3da9], 0x11010101U);
    CHECK_EQ(mock_mmio[0x8005], 0U);
    check_uart_line_lengths("gpu_quiesce_mmhalt");
}

static void test_gpu_warm_quiesce(void)
{
    for (unsigned trial = 0; trial < 5; ++trial) {
        reset_hw(trial == 3 ? "nogpuhalt" : "");
        load_orbis_engines();
        mock_mmio[0x809] = 0x0f3f0f00U; /* FB_LOCATION */
        mock_mmio[0x81a] = 0x400U;      /* FB_OFFSET */
        if (trial == 1) {
            mock_mmio[0x2004] = 0xa0003028U; /* GRBM_STATUS from the stuck GFX probe */
            mock_mmio[0x21a0] = 0x80008600U; /* CP_STAT */
            mock_mmio[0x21c0] = 0x1358U;     /* CP_RB0_RPTR */
            mock_mmio[0x3045] = 0x1400U;     /* CP_RB0_WPTR */
        } else if (trial == 2) {
            mock_mmio[0x393] = 0x40U; /* SDMA1_BUSY */
        } else if (trial == 4) {
            mock_mmio[0x21b6] = ~0U; /* CP_ME_CNTL unavailable, not halted */
        }

        CHECK_EQ(gpu_warm_quiesce(), trial == 0);
        if (trial == 1) {
            CHECK(strstr(disp_out, "warmboot: GPU busy GRBM=a0003028 SRBM2=00000000") != NULL);
            CHECK(strstr(disp_out, "warmboot: GPU CP=80008600 RB0=00001358/00001400") != NULL);
        } else if (trial == 2) {
            CHECK(strstr(disp_out, "warmboot: GPU busy GRBM=00000000 SRBM2=00000040") != NULL);
        } else if (trial == 3) {
            CHECK(strstr(disp_out, "warmboot: GPU halt unconfirmed") != NULL);
            CHECK_EQ(mock_mmio[0x30c0], 1U);
        } else if (trial == 4) {
            CHECK(strstr(disp_out, "warmboot: GPU halt unconfirmed ME=ffffffff") != NULL);
        }
        const char *diagnostics = strstr(disp_out, "warmboot:");
        if (diagnostics) {
            for (const char *line = diagnostics; *line;) {
                const char *end = strchr(line, '\n');
                CHECK(end && end - line <= 63);
                if (!end)
                    break;
                line = end + 1;
            }
        }
    }
}

static void test_fb_default_offset_clamping(void)
{
    const u64 fb1080 = 1920ULL * 4 * 1080; /* ~7.91 MiB */

    /* 1024 MiB VRAM (PS4 linux-1024mb.elf: 0x0f3f0f00) -> +256 MiB */
    CHECK_EQ(gpu_fb_default_offset(0x0f3f0f00U, fb1080), 0x10000000UL);
    /* 512 MiB VRAM (linux-512mb.elf: 0x0f1f0f00) -> +256 MiB */
    CHECK_EQ(gpu_fb_default_offset(0x0f1f0f00U, fb1080), 0x10000000UL);
    /* 256 MiB VRAM (linux-256mb.elf: 0x0f0f0f00) -> +128 MiB */
    CHECK_EQ(gpu_fb_default_offset(0x0f0f0f00U, fb1080), 0x08000000UL);
    /* 64 MiB VRAM -> +32 MiB */
    CHECK_EQ(gpu_fb_default_offset(0x0f030f00U, fb1080), 0x02000000UL);
    /* 32 MiB VRAM -> +16 MiB fallback */
    CHECK_EQ(gpu_fb_default_offset(0x0f010f00U, fb1080), 0x01000000UL);
    /* 16 MiB VRAM -> 0 */
    CHECK_EQ(gpu_fb_default_offset(0x0f000f00U, fb1080), 0UL);
}

static void test_icc_queue_status(void)
{
    struct icc_i2c_q q;

    reset_hw("");
    icc_calls = 0;
    icc_error_call = 1;
    cq_init(&q, 4);
    cq_writereg(&q, 0x70aa, 0);
    CHECK_EQ(cq_exec(&q, ICC_I2C_TIMEOUT_MS), ICC_I2C_E_STATUS);
    CHECK_EQ(q.st[0], 0x05);
    CHECK_EQ(q.st[1], 0x10);
    CHECK(strstr(disp_out, "queue status 05 10, hdr[2..4] 12 34 02, 20B") != NULL);

    cq_init(&q, 4);
    for (unsigned i = 0; i < 63; i++)
        cq_writereg(&q, 0x70aa, 0);
    CHECK_EQ(cq_exec(&q, ICC_I2C_TIMEOUT_MS), ICC_I2C_E_OVERFLOW);
    CHECK_EQ(q.st[0] | q.st[1], 0);
    CHECK_EQ(icc_calls, 1);
    check_uart_line_lengths("icc_queue_status");
}

static void test_bridge_audio_error_does_not_replace_video_result(void)
{
    static const struct disp_mode m = { .hdisplay = 1920, .vdisplay = 1080, .clock = 148500, .vic = 16 };

    reset_hw("");
    disp_devid = 0x9923;
    icc.ok = 1;
    icc_calls = 0;
    icc_error_call = 4;  /* detect, video and audio seq. 0 succeed; seq. 1a fails */

    CHECK_EQ(bridge_detect(), BRIDGE_MN864729);
    CHECK_EQ(bridge_enable(&m), 0);
    CHECK_EQ(icc_calls, 8);  /* detect, video, four audio queues and unmute */
    CHECK_EQ(bridge_audio_err, ICC_I2C_E_STATUS);
    CHECK_EQ(bridge_cq_err, 0);
    CHECK_EQ(bridge_cq_st[0] | bridge_cq_st[1], 0);
    CHECK(strstr(disp_out, "MN864729 audio seq. 1a failed (-3)") != NULL);
    check_uart_line_lengths("bridge_audio_error");
}

int main(void)
{
    test_dce8_planes_off_default();
    test_dce8_keepplanes_optout();
    test_dce8_set_base_and_cursor_off();
    test_gpu_quiesce_modes();
    test_gpu_warm_quiesce();
    test_fb_default_offset_clamping();
    test_icc_queue_status();
    test_bridge_audio_error_does_not_replace_video_result();
    return unit_report();
}
