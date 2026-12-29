/*
 * PROJECT:     PS4OpenNT
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Descriptor table layout of SRV slots 16..127 in a P43D draw slot
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#pragma once

/*
 * The shader compiler and the KMD table builder both use these constants, so
 * this header has no dependencies. SRV slots 0..15 keep the offsets of
 * ps4_wddm_3d.h. Slots 16..127 of a stage form one block at a fixed offset
 * from the table pointer that the stage already receives:
 *
 *   T# or V# of slot n: table + BLOCK + (n - 16) * 32
 *   dimensions of slot n: table + BLOCK + DIM + (n - 16) * 16
 *
 * Only records with SRV sections or HS and DS tables use the draw slot area
 * from PS4_3D_SRV_EXT_BASE on. From the draw slot base:
 *
 *   0x0000  every table and overlay of a plain record
 *   0x1A00  PS block, or CS block of a dispatch
 *   0x2F00  GS block
 *   0x4400  private VS frame: a copy of the VS table and of the SRV part of
 *           the PS table behind it, then the VS block at +0x1A00
 *   0x7300  PM4, or the tables of a tessellation draw whose HS or DS reads one:
 *
 *   0x7300  DS table: CBs and samplers like a VS table, SRVs like a PS table
 *           at +0x300
 *   0x7B00  HS table, like a PS table
 *   0x8100  mip descriptors of the volumes that the HS reads
 *   0x8D00  DS block
 *   0xA200  HS block
 *   0xB700  PM4, or the mip descriptors of the volumes that the DS reads:
 *
 *   0xB700  DS volumes
 *   0xC300  PM4
 */
#define PS4_3D_SRV_SLOTS            128U
#define PS4_3D_SRV_BASE_SLOTS       16U
#define PS4_3D_SRV_EXT_SLOTS        (PS4_3D_SRV_SLOTS - PS4_3D_SRV_BASE_SLOTS)
#define PS4_3D_SRV_EXT_DIM_OFFSET   (PS4_3D_SRV_EXT_SLOTS * 32U)
#define PS4_3D_SRV_EXT_BLOCK_BYTES  (PS4_3D_SRV_EXT_SLOTS * 48U)

/* From the draw slot base. */
#define PS4_3D_SRV_EXT_BASE         0x1A00U
#define PS4_3D_SRV_EXT_GS_BASE      (PS4_3D_SRV_EXT_BASE + PS4_3D_SRV_EXT_BLOCK_BYTES)
#define PS4_3D_SRV_EXT_VS_FRAME     (PS4_3D_SRV_EXT_GS_BASE + PS4_3D_SRV_EXT_BLOCK_BYTES)
#define PS4_3D_SRV_EXT_END          (PS4_3D_SRV_EXT_VS_FRAME + PS4_3D_SRV_EXT_BASE + \
                                     PS4_3D_SRV_EXT_BLOCK_BYTES)

#define PS4_3D_TESS_DS_TBL_OFFSET   PS4_3D_SRV_EXT_END
#define PS4_3D_TESS_HS_TBL_OFFSET   (PS4_3D_TESS_DS_TBL_OFFSET + 0x800U)
#define PS4_3D_TESS_DS_BLOCK        (PS4_3D_TESS_DS_TBL_OFFSET + PS4_3D_SRV_EXT_BASE)
#define PS4_3D_TESS_HS_BLOCK        (PS4_3D_TESS_DS_BLOCK + PS4_3D_SRV_EXT_BLOCK_BYTES)
#define PS4_3D_TESS_TBL_END         (PS4_3D_TESS_HS_BLOCK + PS4_3D_SRV_EXT_BLOCK_BYTES)
/* 12 mips of 32 bytes for each of the slots 0..7. */
#define PS4_3D_TESS_VOLUME_BYTES    0xC00U
#define PS4_3D_TESS_HS_VOLUMES      (PS4_3D_TESS_DS_BLOCK - PS4_3D_TESS_VOLUME_BYTES)
#define PS4_3D_TESS_DS_VOLUMES      PS4_3D_TESS_TBL_END
#define PS4_3D_TESS_VOLUME_END      (PS4_3D_TESS_DS_VOLUMES + PS4_3D_TESS_VOLUME_BYTES)

/* From the table pointer of the stage. A DS uses the offset of a VS. */
#define PS4_3D_VS_TBL_SRV_BLOCK     PS4_3D_SRV_EXT_BASE
#define PS4_3D_CS_TBL_SRV_BLOCK     PS4_3D_SRV_EXT_BASE
#define PS4_3D_PS_TBL_SRV_BLOCK     (PS4_3D_SRV_EXT_BASE - 0x300U)
#define PS4_3D_GS_TBL_SRV_BLOCK     (PS4_3D_SRV_EXT_GS_BASE - 0xB00U)
#define PS4_3D_HS_TBL_SRV_BLOCK     (PS4_3D_TESS_HS_BLOCK - PS4_3D_TESS_HS_TBL_OFFSET)
#define PS4_3D_HS_TBL_VOLUMES       (PS4_3D_TESS_HS_VOLUMES - PS4_3D_TESS_HS_TBL_OFFSET)
#define PS4_3D_DS_TBL_VOLUMES       (PS4_3D_TESS_DS_VOLUMES - PS4_3D_TESS_DS_TBL_OFFSET)

/* V# of the scratch ring, behind the slots of a table. LS, ES and DS use the offset
 * of a VS, HS and GS that of a PS. */
#define PS4_3D_VS_TBL_SCRATCH       0x290U
#define PS4_3D_PS_TBL_SCRATCH       0x4E0U
#define PS4_3D_CS_TBL_SCRATCH       0x6E0U

#define PS4_3D_SRV_BLOCK_DESC(Block, Slot) \
    ((Block) + ((Slot) - PS4_3D_SRV_BASE_SLOTS) * 32U)
#define PS4_3D_SRV_BLOCK_DIM(Block, Slot) \
    ((Block) + PS4_3D_SRV_EXT_DIM_OFFSET + ((Slot) - PS4_3D_SRV_BASE_SLOTS) * 16U)
