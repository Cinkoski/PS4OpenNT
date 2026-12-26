/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bonaire shaders for the private split VS SRV draw probe
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#define PS4_SRV_PROBE_RSRC1 0x002C0101UL /* 8 VGPRs, 40 SGPRs including special registers. */
#define PS4_SRV_PROBE_VS_SLOT (PS4_3D_MAX_VS_SRVS - 1UL)

/* Fullscreen triangle from v0; load red from VS slot 7 and export param0.x. */
static const ULONG Ps4GcnVsSeparateSrvProbe[] =
{
    0x7E060280UL, 0x7E0802F2UL, 0x7E0A02FFUL, 0x40400000UL, /* v3=0, v4=1.0, v5=3.0 */
    0x7D840081UL, 0x00020AF3UL, 0x7D840082UL, 0x00040AF3UL, /* x/y from vertex ID */
    0xBE9403FFUL, PS4_3D_VS_SRV_TABLE_OFFSET + PS4_SRV_PROBE_VS_SLOT * 32UL, /* s_mov_b32 s20, byte offset */
    0xC0CC0014UL, 0x7E0A0280UL, 0x7E0C0280UL, 0xBF8C007FUL, /* load desc, v[5:6]=0, wait */
    0xF0001100UL, 0x00060705UL, 0xBF8C0F70UL,               /* image_load v7, v[5:6], s[24:31] dmask:1 unorm; wait */
    0xF80008CFUL, 0x04030201UL, 0xF8000201UL, 0x00000007UL, /* exp pos0; exp param0.x */
    0xBF810000UL
};

/* Load the PS descriptor, wait, read (0,0).r, wait and multiply into v2. */
#define PS4_SRV_PROBE_PS_LOAD(Slot) \
    (0xC0CC0100UL | ((PS4_3D_PS_TBL_SRV_OFFSET + (Slot) * 32UL) / 4UL)), 0xBF8C007FUL, \
    0xF0001100UL, 0x00060604UL, 0xBF8C0F70UL, 0x10040D02UL

/* Export (VS.r * PS0.r * ... * PS7.r, VS.r, 0, 1). */
static const ULONG Ps4GcnPsSeparateSrvProbe[] =
{
    0xBEFC0310UL, 0xC8080000UL, 0xC8090001UL, 0x7E060302UL, /* m0=s16; interpolate attr0.x and save */
    0x7E080280UL, 0x7E0A0280UL, 0xBE980406UL, 0xBE9A0408UL, /* v[4:5]=0; align inline slot 0 desc */
    0xBE9C040AUL, 0xBE9E040CUL, 0xF0001100UL, 0x00060604UL,
    0xBF8C0F70UL, 0x10040D02UL,
    PS4_SRV_PROBE_PS_LOAD(1), PS4_SRV_PROBE_PS_LOAD(2), PS4_SRV_PROBE_PS_LOAD(3),
    PS4_SRV_PROBE_PS_LOAD(4), PS4_SRV_PROBE_PS_LOAD(5), PS4_SRV_PROBE_PS_LOAD(6), PS4_SRV_PROBE_PS_LOAD(7),
    0x7E0C02F2UL, 0xF800180FUL, 0x06040302UL, 0xBF810000UL /* exp mrt0 v2, v3, v4, v6 done vm */
};

#undef PS4_SRV_PROBE_PS_LOAD
