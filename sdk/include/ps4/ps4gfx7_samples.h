/*
 * PROJECT:     LiberNT PS4 GPU
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     D3D11 standard multisample positions shared by shaders and PM4
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

/* Signed 4-bit offsets in sixteenths of a pixel, sample zero at the LSB. */
#define PS4_GFX7_SAMPLES_4_X 0x00002A6Eu
#define PS4_GFX7_SAMPLES_4_Y 0x000062EAu
#define PS4_GFX7_SAMPLES_8_X 0x739BD5F1u
#define PS4_GFX7_SAMPLES_8_Y 0x97F5B13Du
