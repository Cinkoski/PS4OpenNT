/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Domain shader that stores its input registers for the tessellation probe
 */

/* User SGPRs of Ps4GcnCompileDxbcDs: s[6:9] = off-chip ring, s10 = patches per group.
 * Each patch stores one record at PS4_TESS_PROBE_DUMP_OFFSET + 32 * primitive ID, with
 * soffset 0, so that a wrong system SGPR cannot move the store. Every vertex has the
 * same position: the draw covers no pixel. */
.section .text.ds,"ax",@progbits
    s_mov_b64 s[24:25], s[6:7]
    s_mov_b64 s[26:27], s[8:9]
    v_lshlrev_b32_e32 v4, 5, v3
    v_add_i32_e32 v4, vcc, 0x7ef000, v4
    v_mov_b32_e32 v5, s16
    v_mov_b32_e32 v6, s17
    v_mov_b32_e32 v7, v2
    v_mov_b32_e32 v8, v3
    buffer_store_dwordx4 v[5:8], v4, s[24:27], 0 offen glc
    s_waitcnt vmcnt(0) & expcnt(0) & lgkmcnt(0)
    v_mov_b32_e32 v5, s10
    v_mov_b32_e32 v6, v0
    v_mov_b32_e32 v7, v1
    v_mov_b32_e32 v8, 1.0
    buffer_store_dwordx4 v[5:8], v4, s[24:27], 0 offen offset:16 glc
    s_waitcnt vmcnt(0) & expcnt(0) & lgkmcnt(0)
    v_mov_b32_e32 v5, 0
    exp pos0 v5, v5, v5, v8 done
    exp param0 v5, v5, v5, v5
    s_endpgm
