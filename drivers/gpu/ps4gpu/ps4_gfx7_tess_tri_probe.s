/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Standalone CIK ISA for a private one-patch tessellation probe
 */

/* No attributes cross shader stages in this probe. */
.section .text.ls,"ax",@progbits
    s_endpgm

/* s[0:3] = unswizzled raw TF-ring descriptor, s4 = off-chip offset (unused),
 * s5 = VGT TF-ring byte offset. v1[7:0] is the relative patch ID and v1[12:8]
 * is the invocation ID. Exactly one lane writes the sole patch's record. */
.section .text.hs,"ax",@progbits
    v_and_b32_e32 v2, 0x1fff, v1
    v_cmpx_eq_u32_e32 vcc, 0, v2
    s_cbranch_execz .Lhs_end
    v_mov_b32_e32 v2, 0x80000000
    buffer_store_dword v2, off, s[0:3], s5 glc
    v_mov_b32_e32 v2, 1.0
    v_mov_b32_e32 v3, 1.0
    v_mov_b32_e32 v4, 1.0
    v_mov_b32_e32 v5, 1.0
    buffer_store_dwordx4 v[2:5], off, s[0:3], s5 offset:4 glc
    s_waitcnt vmcnt(0)
.Lhs_end:
    s_endpgm

/* DS runs as VS without GS. v0/v1 are domain U/V; no patch memory is read. */
.section .text.ds,"ax",@progbits
    v_add_f32_e32 v0, -0.5, v0
    v_add_f32_e32 v1, -0.5, v1
    v_mov_b32_e32 v2, 0.5
    v_mov_b32_e32 v3, 1.0
    exp pos0 v0, v1, v2, v3 done
    s_endpgm
