/*
 * PROJECT:     LiberNT PS4 graphics
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shared metadata for independently placed MSAA SRV slices
 */
#pragma once

/* Image word 7 is ignored by GFX7. Bit 0 remains the center-pattern flag.
 * Bits 1:20 hold the reservation stride in pages; bits 21:29 hold the
 * padding before the first aligned image, also in pages. */
#define PS4_GFX7_MSAA_SLICE_PAGE_SHIFT 12u
#define PS4_GFX7_MSAA_SLICE_STRIDE_SHIFT 1u
#define PS4_GFX7_MSAA_SLICE_STRIDE_BITS 20u
#define PS4_GFX7_MSAA_SLICE_PAD_SHIFT 21u
#define PS4_GFX7_MSAA_BASE_ALIGN (2UL * 1024UL * 1024UL)
