/*
 * PROJECT:     PS4 GPU Kernel Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     GFX7 scratch ring descriptor and register values
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#pragma once

/*
 * The register values follow ac_get_scratch_tmpring_size() of Mesa, the V#
 * getScratchRsrcWords23() and the frame lowering of LLVM.
 *
 * WAVES is a limit of the whole GPU, not of a shader engine or compute unit,
 * and WAVESIZE counts KiB on GFX7. The SPI hands out ring slots of WAVESIZE
 * bytes and passes the byte offset of the slot to the wave.
 */
#define PS4_GFX7_REG_SPI_TMPRING_SIZE       0xA1BAUL /* context, 0x286E8 */
#define PS4_GFX7_REG_COMPUTE_TMPRING_SIZE   0x2E18UL /* SH, 0xB860 */
#define PS4_GFX7_REG_LATE_ALLOC_VS          0x2C47UL /* SH, 0xB11C */

#define PS4_GFX7_TMPRING_WAVESIZE_SHIFT     12UL

/* The ring has passed Ps4WddmValidScratchRing. */
static __inline ULONG
Ps4Gfx7ScratchTmpring(const PS4_3D_SRV_BINDING *Ring)
{
    ULONG Waves = Ring->ByteSize / Ring->Width;

    if (Waves > PS4_3D_SCRATCH_MAX_WAVES)
        Waves = PS4_3D_SCRATCH_MAX_WAVES;
    return Waves | (Ring->Width / PS4_3D_SCRATCH_WAVE_ALIGN) << PS4_GFX7_TMPRING_WAVESIZE_SHIFT;
}

/*
 * One dword of each of the 64 threads lies next to that of the next thread:
 * SWIZZLE_ENABLE, 4-byte elements and an index stride of 64, with the index
 * taken from the thread ID. The wave offset in SOFFSET is not swizzled.
 */
static __inline VOID
Ps4Gfx7BuildScratchDesc(ULONGLONG RingMc, PULONG Desc)
{
    Desc[0] = (ULONG)RingMc;
    Desc[1] = (ULONG)((RingMc >> 32) & 0xFFFFULL) | (1UL << 31); /* STRIDE = 0, SWIZZLE_ENABLE */
    Desc[2] = 0xFFFFFFFFUL;                                      /* NUM_RECORDS */
    Desc[3] = 4UL | (5UL << 3) | (6UL << 6) | (7UL << 9) |       /* DST_SEL_XYZW */
              (7UL << 12) |                                      /* NUM_FORMAT_FLOAT */
              (4UL << 15) |                                      /* DATA_FORMAT_32 */
              (1UL << 19) |                                      /* ELEMENT_SIZE = 4 bytes */
              (3UL << 21) |                                      /* INDEX_STRIDE = 64 */
              (1UL << 23);                                       /* ADD_TID_ENABLE */
}
