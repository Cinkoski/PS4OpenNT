/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Standalone Host Test & AMD GCN 1.1 (CIK / Bonaire / gfx704) Bit-Exact ISA
 * Verification Suite for the ps4ogl GLSL -> GCN 1.1 Compiler.
 *
 * Mirrors dll/directx/ps4d3d11/test_dxbc_gcn.c:
 *   1. Compiles realistic GLSL Core 3.30, Compatibility 1.20/1.30, and WineD3D
 *      vertex + fragment shader pairs via GlslGcnLinkProgram().
 *   2. Verifies reflection metadata (attributes, uniforms, UBOs, samplers,
 *      SPI_PS_INPUT_ENA / SPI_PS_INPUT_CNTL, PGM_RSRC1/2, SGPR/VGPR counts,
 *      FragCoordParams, UsedCbMask / UsedSrvMask / UsedSamplerMask / UsedVbMask).
 *   3. Disassembles every emitted VS and PS instruction with an independent
 *      GCN 1.1 (CIK) decoder and re-assembles the output with
 *      `/usr/bin/llvm-mc -triple=amdgcn-- -mcpu=bonaire -filetype=obj`,
 *      checking byte-for-byte identity for the ELF `.text` exercised here.
 *      This is an encoding check; shader semantics are executed by the host
 *      tests/host/ps4ogl/glsl-gcn-semantics-test.c suite.
 *   4. Validates CIK ABI invariants (VS v0+s10, s11+v3 instancing, exp pos0 done,
 *      PS m0=s16, WQM before v_interp_*, EXEC restore before MRT/MRTZ export,
 *      branch target alignment, register bounds, descriptor alignment).
 *   5. Verifies negative error cases return FALSE cleanly with an error log.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "glsl_gcn.h"

/* ============================================================================
 * Complete AMD GCN 1.1 (CIK / Bonaire / gfx704) Disassembler + Validator
 * ============================================================================ */

static void
fmt_ssrc(uint32_t s, int is64, int has_lit, uint32_t lit, char *out, size_t n)
{
    if (s <= 103u)
    {
        if (is64) snprintf(out, n, "s[%u:%u]", s, s + 1u);
        else      snprintf(out, n, "s%u", s);
    }
    else if (s == 0x6Au) snprintf(out, n, "vcc");
    else if (s == 0x7Cu) snprintf(out, n, "m0");
    else if (s == 0x7Eu) snprintf(out, n, "exec");
    else if (s >= 0x80u && s <= 0xC0u) snprintf(out, n, "%u", s - 0x80u);
    else if (s >= 0xC1u && s <= 0xD0u) snprintf(out, n, "-%u", s - 0xC0u);
    else if (s == 0xF0u) snprintf(out, n, "0.5");
    else if (s == 0xF1u) snprintf(out, n, "-0.5");
    else if (s == 0xF2u) snprintf(out, n, "1.0");
    else if (s == 0xF3u) snprintf(out, n, "-1.0");
    else if (s == 0xF4u) snprintf(out, n, "2.0");
    else if (s == 0xF5u) snprintf(out, n, "-2.0");
    else if (s == 0xF6u) snprintf(out, n, "4.0");
    else if (s == 0xF7u) snprintf(out, n, "-4.0");
    else if (s == 0xFFu && has_lit) snprintf(out, n, "0x%x", lit);
    else snprintf(out, n, "<bad_ssrc_%u>", s);
}

static void
fmt_vsrc(uint32_t s, int has_lit, uint32_t lit, int has_abs, int has_neg, char *out, size_t n)
{
    char inner[48];
    if (s >= 256u && s < 512u)
        snprintf(inner, sizeof(inner), "v%u", s - 256u);
    else
        fmt_ssrc(s, 0, has_lit, lit, inner, sizeof(inner));

    if (has_abs && has_neg) snprintf(out, n, "-|%s|", inner);
    else if (has_abs)       snprintf(out, n, "|%s|", inner);
    else if (has_neg)       snprintf(out, n, "-%s", inner);
    else                    snprintf(out, n, "%s", inner);
}

static void
fmt_reg_range(char prefix, uint32_t base, uint32_t cnt, char *out, size_t n)
{
    if (cnt <= 1u) snprintf(out, n, "%c%u", prefix, base);
    else           snprintf(out, n, "%c[%u:%u]", prefix, base, base + cnt - 1u);
}

typedef struct _VERIFY_STATS
{
    uint32_t InstCount;
    uint32_t UnknownCount;
    uint32_t BranchCount;
    uint32_t BadBranchTargets;
    int      HasEndpgm;
    int      HasMovM0S16;
    int      HasExpPos0;
    int      HasExpPos0Done;
    int      HasExpPos0Vm;
    int      HasExpParamDone;
    uint32_t ExpParamMask;
    uint32_t ExpMrtMask;
    int      HasExpMrtDoneVm;
    int      HasExpMrt0Compr;
    int      HasExpMrtz;
    int      HasExpMrtzDoneVm;
    int      HasExpNullDoneVm;
    int      HasFirstExp;
    uint32_t FirstExpPc;
    int      HasSaveExec;
    uint32_t SaveExecPc;
    uint32_t SaveExecSgpr;
    int      HasWqmExec;
    uint32_t WqmPc;
    int      HasVinterp;
    uint32_t FirstVinterpPc;
    int      HasFlatInterp;
    uint8_t  VinterpChannels[3][4][GLSL_GCN_MAX_VARYINGS]; /* op, source, parameter */
    int      HasRestoreExec;
    uint32_t LastRestoreExecPc;
    int      HasDiscardKill;
    int      HasAddS10V0;
    int      HasAddS11V3;
    uint32_t DsSwizzleCount;
    uint32_t MimgCount;
    uint32_t MimgUnnormalizedLzCount;
    uint32_t MimgCmpExplicitCount;
    uint32_t MaxVgprSeen;
    uint32_t MaxSgprSeen;
    uint32_t MisalignedDescCount;
} VERIFY_STATS;

static uint32_t
popcount4(uint32_t m)
{
    uint32_t c = 0u;
    if (m & 1u) c++;
    if (m & 2u) c++;
    if (m & 4u) c++;
    if (m & 8u) c++;
    return c;
}

static void
track_v(VERIFY_STATS *st, uint32_t base, uint32_t cnt)
{
    if (cnt > 0u && base + cnt - 1u > st->MaxVgprSeen)
        st->MaxVgprSeen = base + cnt - 1u;
}

static void
track_s(VERIFY_STATS *st, uint32_t base, uint32_t cnt)
{
    if (base < 104u && cnt > 0u && base + cnt - 1u > st->MaxSgprSeen)
        st->MaxSgprSeen = base + cnt - 1u;
}

static int
disassemble_gcn11(const uint32_t *code, uint32_t dwords, FILE *asm_out, VERIFY_STATS *st)
{
    uint8_t *is_inst_start = (uint8_t *)calloc(dwords + 1u, 1u);
    uint8_t *is_label      = (uint8_t *)calloc(dwords + 1u, 1u);
    uint32_t pc;
    int pass;

    memset(st, 0, sizeof(*st));
    if (!is_inst_start || !is_label)
    {
        free(is_inst_start);
        free(is_label);
        return -1;
    }

    for (pass = 0; pass < 2; ++pass)
    {
        if (pass == 1)
            fprintf(asm_out, "\t.text\n");

        pc = 0u;
        while (pc < dwords)
        {
            uint32_t dw0 = code[pc];
            uint32_t inst_dws = 1u;
            char line[256];
            line[0] = '\0';

            if (pass == 0)
                is_inst_start[pc] = 1u;
            if (pass == 1 && is_label[pc])
                fprintf(asm_out, ".L%u:\n", pc);

            /* 1. SOPP: 1011 1111 1000 .... */
            if ((dw0 & 0xFF800000u) == 0xBF800000u)
            {
                uint32_t op = (dw0 >> 16) & 0x7Fu;
                int16_t simm = (int16_t)(dw0 & 0xFFFFu);
                const char *mnem = NULL;
                int is_br = 0;
                switch (op)
                {
                    case 0x00u: snprintf(line, sizeof(line), "s_nop %u", (unsigned)(dw0 & 0xFFFFu)); break;
                    case 0x01u:
                        snprintf(line, sizeof(line), "s_endpgm");
                        if (pass == 1 && pc + 1u == dwords) st->HasEndpgm = 1;
                        break;
                    case 0x02u: mnem = "s_branch"; is_br = 1; break;
                    case 0x04u: mnem = "s_cbranch_scc0"; is_br = 1; break;
                    case 0x05u: mnem = "s_cbranch_scc1"; is_br = 1; break;
                    case 0x06u: mnem = "s_cbranch_vccz"; is_br = 1; break;
                    case 0x07u: mnem = "s_cbranch_vccnz"; is_br = 1; break;
                    case 0x08u: mnem = "s_cbranch_execz"; is_br = 1; break;
                    case 0x09u: mnem = "s_cbranch_execnz"; is_br = 1; break;
                    case 0x0Au: snprintf(line, sizeof(line), "s_barrier"); break;
                    case 0x0Cu:
                    {
                        uint32_t u = dw0 & 0xFFFFu;
                        if (u == 0x0070u) snprintf(line, sizeof(line), "s_waitcnt vmcnt(0) lgkmcnt(0)");
                        else if (u == 0x0F70u) snprintf(line, sizeof(line), "s_waitcnt vmcnt(0)");
                        else if (u == 0x007Fu) snprintf(line, sizeof(line), "s_waitcnt lgkmcnt(0)");
                        else snprintf(line, sizeof(line), "s_waitcnt 0x%x", u);
                        break;
                    }
                    default:
                        snprintf(line, sizeof(line), "<unknown_sopp_0x%x>", op);
                        if (pass == 1) st->UnknownCount++;
                        break;
                }
                if (is_br)
                {
                    int32_t target = (int32_t)(pc + 1u) + (int32_t)simm;
                    if (pass == 0 && target >= 0 && (uint32_t)target < dwords)
                        is_label[target] = 1u;
                    if (pass == 1)
                    {
                        st->BranchCount++;
                        if (target < 0 || (uint32_t)target >= dwords || !is_inst_start[target])
                            st->BadBranchTargets++;
                    }
                    snprintf(line, sizeof(line), "%s .L%d", mnem, (int)target);
                }
            }
            /* 2. SOP1: 1011 1110 1... .... */
            else if ((dw0 & 0xFF800000u) == 0xBE800000u)
            {
                uint32_t sdst = (dw0 >> 16) & 0x7Fu;
                uint32_t op = (dw0 >> 8) & 0xFFu;
                uint32_t ssrc0 = dw0 & 0xFFu;
                int is64 = (op == 0x04u || op == 0x08u || op == 0x0Au || op == 0x24u || op == 0x25u);
                uint32_t lit = 0u;
                char dstr[32], sstr[32];
                const char *mnem = NULL;
                if (ssrc0 == 0xFFu && pc + 1u < dwords) { lit = code[pc + 1u]; inst_dws = 2u; }
                switch (op)
                {
                    case 0x03u: mnem = "s_mov_b32"; break;
                    case 0x04u: mnem = "s_mov_b64"; break;
                    case 0x08u: mnem = "s_not_b64"; break;
                    case 0x0Au: mnem = "s_wqm_b64"; break;
                    case 0x24u: mnem = "s_and_saveexec_b64"; break;
                    case 0x25u: mnem = "s_or_saveexec_b64"; break;
                    default: break;
                }
                if (pass == 1)
                {
                    if (dw0 == 0xBEFC0310u) st->HasMovM0S16 = 1;
                    if (dw0 == 0xBEFE0A7Eu)
                    {
                        st->HasWqmExec = 1;
                        st->WqmPc = pc;
                    }
                    if (op == 0x04u && ssrc0 == 0x7Eu && sdst < 104u && !st->HasSaveExec)
                    {
                        st->HasSaveExec = 1;
                        st->SaveExecPc = pc;
                        st->SaveExecSgpr = sdst;
                    }
                    if (op == 0x04u && sdst == 0x7Eu && ssrc0 < 104u)
                    {
                        st->HasRestoreExec = 1;
                        st->LastRestoreExecPc = pc;
                    }
                    track_s(st, sdst, is64 ? 2u : 1u);
                    track_s(st, ssrc0, is64 ? 2u : 1u);
                }
                if (mnem)
                {
                    fmt_ssrc(sdst, is64, 0, 0u, dstr, sizeof(dstr));
                    fmt_ssrc(ssrc0, is64, inst_dws == 2u, lit, sstr, sizeof(sstr));
                    snprintf(line, sizeof(line), "%s %s, %s", mnem, dstr, sstr);
                }
                else
                {
                    snprintf(line, sizeof(line), "<unknown_sop1_0x%x>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 3. SOP2: 10.. .... (not 1011 11..) */
            else if ((dw0 & 0xC0000000u) == 0x80000000u && (dw0 & 0xFC000000u) != 0xBC000000u)
            {
                uint32_t op = (dw0 >> 23) & 0x7Fu;
                uint32_t sdst = (dw0 >> 16) & 0x7Fu;
                uint32_t ssrc1 = (dw0 >> 8) & 0xFFu;
                uint32_t ssrc0 = dw0 & 0xFFu;
                int is64 = (op == 0x0Fu || op == 0x11u || op == 0x13u || op == 0x15u);
                uint32_t lit = 0u;
                char dstr[32], s0str[32], s1str[32];
                const char *mnem = NULL;
                if ((ssrc0 == 0xFFu || ssrc1 == 0xFFu) && pc + 1u < dwords) { lit = code[pc + 1u]; inst_dws = 2u; }
                switch (op)
                {
                    case 0x00u: mnem = "s_add_u32"; break;
                    case 0x0Fu: mnem = "s_and_b64"; break;
                    case 0x11u: mnem = "s_or_b64"; break;
                    case 0x13u: mnem = "s_xor_b64"; break;
                    case 0x15u: mnem = "s_andn2_b64"; break;
                    case 0x1Eu: mnem = "s_lshl_b32"; break;
                    case 0x26u: mnem = "s_mul_i32"; break;
                    default: break;
                }
                if (pass == 1)
                {
                    if (op == 0x0Fu && sdst == 0x7Eu && (ssrc0 == 0x7Eu || ssrc1 == 0x7Eu))
                    {
                        st->HasRestoreExec = 1;
                        st->LastRestoreExecPc = pc;
                    }
                    if (op == 0x15u && sdst == st->SaveExecSgpr && st->HasSaveExec)
                        st->HasDiscardKill = 1;
                    track_s(st, sdst, is64 ? 2u : 1u);
                    track_s(st, ssrc0, is64 ? 2u : 1u);
                    track_s(st, ssrc1, is64 ? 2u : 1u);
                }
                if (mnem)
                {
                    fmt_ssrc(sdst, is64, 0, 0u, dstr, sizeof(dstr));
                    fmt_ssrc(ssrc0, is64, ssrc0 == 0xFFu, lit, s0str, sizeof(s0str));
                    fmt_ssrc(ssrc1, is64, ssrc1 == 0xFFu, lit, s1str, sizeof(s1str));
                    snprintf(line, sizeof(line), "%s %s, %s, %s", mnem, dstr, s0str, s1str);
                }
                else
                {
                    snprintf(line, sizeof(line), "<unknown_sop2_0x%x>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 4. SMRD: 1100 0... */
            else if ((dw0 & 0xF8000000u) == 0xC0000000u)
            {
                uint32_t op = (dw0 >> 22) & 0x1Fu;
                uint32_t sdst = (dw0 >> 15) & 0x7Fu;
                uint32_t sbase = ((dw0 >> 9) & 0x3Fu) << 1;
                uint32_t imm = (dw0 >> 8) & 1u;
                uint32_t off = dw0 & 0xFFu;
                uint32_t dcnt = 1u, bcnt = (op >= 0x08u) ? 4u : 2u;
                const char *mnem = NULL;
                char dstr[32], bstr[32], ostr[32];
                switch (op)
                {
                    case 0x00u: mnem = "s_load_dword"; dcnt = 1u; break;
                    case 0x01u: mnem = "s_load_dwordx2"; dcnt = 2u; break;
                    case 0x02u: mnem = "s_load_dwordx4"; dcnt = 4u; break;
                    case 0x03u: mnem = "s_load_dwordx8"; dcnt = 8u; break;
                    case 0x08u: mnem = "s_buffer_load_dword"; dcnt = 1u; break;
                    case 0x09u: mnem = "s_buffer_load_dwordx2"; dcnt = 2u; break;
                    case 0x0Au: mnem = "s_buffer_load_dwordx4"; dcnt = 4u; break;
                    default: break;
                }
                if (pass == 1)
                {
                    track_s(st, sdst, dcnt);
                    track_s(st, sbase, bcnt);
                    if (bcnt == 4u && (sbase & 3u)) st->MisalignedDescCount++;
                    if (dcnt >= 4u && (sdst & 3u)) st->MisalignedDescCount++;
                    if (!imm) track_s(st, off, 1u);
                }
                if (mnem)
                {
                    fmt_reg_range('s', sdst, dcnt, dstr, sizeof(dstr));
                    fmt_reg_range('s', sbase, bcnt, bstr, sizeof(bstr));
                    if (imm) snprintf(ostr, sizeof(ostr), "0x%x", off);
                    else     snprintf(ostr, sizeof(ostr), "s%u", off);
                    snprintf(line, sizeof(line), "%s %s, %s, %s", mnem, dstr, bstr, ostr);
                }
                else
                {
                    snprintf(line, sizeof(line), "<unknown_smrd_0x%x>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 5. VINTRP: 1100 10.. */
            else if ((dw0 & 0xFC000000u) == 0xC8000000u)
            {
                uint32_t vdst = (dw0 >> 18) & 0xFFu;
                uint32_t op = (dw0 >> 16) & 3u;
                uint32_t attr = (dw0 >> 10) & 0x3Fu;
                uint32_t chan = (dw0 >> 8) & 3u;
                uint32_t vsrc = dw0 & 0xFFu;
                static const char chs[4] = { 'x', 'y', 'z', 'w' };
                if (pass == 1)
                {
                    if (!st->HasVinterp)
                    {
                        st->HasVinterp = 1;
                        st->FirstVinterpPc = pc;
                    }
                    if (op == 2u) st->HasFlatInterp = 1;
                    if (op < 3u && vsrc < 4u && attr < GLSL_GCN_MAX_VARYINGS)
                        st->VinterpChannels[op][vsrc][attr] |= 1u << chan;
                    track_v(st, vdst, 1u);
                    if (op != 2u) track_v(st, vsrc, 1u);
                }
                if (op == 0u)
                    snprintf(line, sizeof(line), "v_interp_p1_f32 v%u, v%u, attr%u.%c", vdst, vsrc, attr, chs[chan]);
                else if (op == 1u)
                    snprintf(line, sizeof(line), "v_interp_p2_f32 v%u, v%u, attr%u.%c", vdst, vsrc, attr, chs[chan]);
                else if (op == 2u)
                    snprintf(line, sizeof(line), "v_interp_mov_f32 v%u, p%u, attr%u.%c",
                             vdst, (vsrc == 2u) ? 0u : (vsrc == 0u ? 10u : 20u), attr, chs[chan]);
                else
                {
                    snprintf(line, sizeof(line), "<unknown_vinterp_%u>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 6. VOP1: 0111 111. */
            else if ((dw0 & 0xFE000000u) == 0x7E000000u)
            {
                uint32_t vdst = (dw0 >> 17) & 0xFFu;
                uint32_t op = (dw0 >> 9) & 0xFFu;
                uint32_t src0 = dw0 & 0x1FFu;
                uint32_t lit = 0u;
                char s0[64];
                const char *mnem = NULL;
                if (src0 == 0xFFu && pc + 1u < dwords) { lit = code[pc + 1u]; inst_dws = 2u; }
                switch (op)
                {
                    case 0x01u: mnem = "v_mov_b32_e32"; break;
                    case 0x05u: mnem = "v_cvt_f32_i32_e32"; break;
                    case 0x06u: mnem = "v_cvt_f32_u32_e32"; break;
                    case 0x07u: mnem = "v_cvt_u32_f32_e32"; break;
                    case 0x08u: mnem = "v_cvt_i32_f32_e32"; break;
                    case 0x0Au: mnem = "v_cvt_f16_f32_e32"; break;
                    case 0x0Bu: mnem = "v_cvt_f32_f16_e32"; break;
                    case 0x20u: mnem = "v_fract_f32_e32"; break;
                    case 0x21u: mnem = "v_trunc_f32_e32"; break;
                    case 0x22u: mnem = "v_ceil_f32_e32"; break;
                    case 0x23u: mnem = "v_rndne_f32_e32"; break;
                    case 0x24u: mnem = "v_floor_f32_e32"; break;
                    case 0x25u: mnem = "v_exp_f32_e32"; break;
                    case 0x27u: mnem = "v_log_f32_e32"; break;
                    case 0x2Au: mnem = "v_rcp_f32_e32"; break;
                    case 0x2Eu: mnem = "v_rsq_f32_e32"; break;
                    case 0x33u: mnem = "v_sqrt_f32_e32"; break;
                    case 0x35u: mnem = "v_sin_f32_e32"; break;
                    case 0x36u: mnem = "v_cos_f32_e32"; break;
                    case 0x37u: mnem = "v_not_b32_e32"; break;
                    case 0x38u: mnem = "v_bfrev_b32_e32"; break;
                    case 0x39u: mnem = "v_ffbh_u32_e32"; break;
                    case 0x3Au: mnem = "v_ffbl_b32_e32"; break;
                    case 0x3Bu: mnem = "v_ffbh_i32_e32"; break;
                    case 0x3Fu: mnem = "v_frexp_exp_i32_f32_e32"; break;
                    case 0x40u: mnem = "v_frexp_mant_f32_e32"; break;
                    default: break;
                }
                if (pass == 1)
                {
                    track_v(st, vdst, 1u);
                    if (src0 >= 256u) track_v(st, src0 - 256u, 1u);
                    else track_s(st, src0, 1u);
                }
                if (mnem)
                {
                    fmt_vsrc(src0, inst_dws == 2u, lit, 0, 0, s0, sizeof(s0));
                    snprintf(line, sizeof(line), "%s v%u, %s", mnem, vdst, s0);
                }
                else
                {
                    snprintf(line, sizeof(line), "<unknown_vop1_0x%x>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 7. VOP2: 0... .... (excluding VOP1 0111111x and VOPC 0111110x) */
            else if ((dw0 & 0x80000000u) == 0u && (dw0 & 0xFC000000u) != 0x7C000000u)
            {
                uint32_t op = (dw0 >> 25) & 0x3Fu;
                uint32_t vdst = (dw0 >> 17) & 0xFFu;
                uint32_t vsrc1 = (dw0 >> 9) & 0xFFu;
                uint32_t src0 = dw0 & 0x1FFu;
                uint32_t lit = 0u;
                char s0[64];
                const char *mnem = NULL;
                int has_vcc_dst = 0;
                int has_vcc_src = 0;
                if (src0 == 0xFFu && pc + 1u < dwords) { lit = code[pc + 1u]; inst_dws = 2u; }
                switch (op)
                {
                    case 0x00u: mnem = "v_cndmask_b32_e32"; has_vcc_src = 1; break;
                    case 0x03u: mnem = "v_add_f32_e32"; break;
                    case 0x04u: mnem = "v_sub_f32_e32"; break;
                    case 0x05u: mnem = "v_subrev_f32_e32"; break;
                    case 0x07u: mnem = "v_mul_legacy_f32_e32"; break;
                    case 0x08u: mnem = "v_mul_f32_e32"; break;
                    case 0x0Fu: mnem = "v_min_f32_e32"; break;
                    case 0x10u: mnem = "v_max_f32_e32"; break;
                    case 0x11u: mnem = "v_min_i32_e32"; break;
                    case 0x12u: mnem = "v_max_i32_e32"; break;
                    case 0x13u: mnem = "v_min_u32_e32"; break;
                    case 0x14u: mnem = "v_max_u32_e32"; break;
                    case 0x16u: mnem = "v_lshrrev_b32_e32"; break;
                    case 0x18u: mnem = "v_ashrrev_i32_e32"; break;
                    case 0x1Au: mnem = "v_lshlrev_b32_e32"; break;
                    case 0x1Bu: mnem = "v_and_b32_e32"; break;
                    case 0x1Cu: mnem = "v_or_b32_e32"; break;
                    case 0x1Du: mnem = "v_xor_b32_e32"; break;
                    case 0x1Fu: mnem = "v_mac_f32_e32"; break;
                    case 0x25u: mnem = "v_add_i32_e32"; has_vcc_dst = 1; break;
                    case 0x26u: mnem = "v_sub_i32_e32"; has_vcc_dst = 1; break;
                    case 0x27u: mnem = "v_subrev_i32_e32"; has_vcc_dst = 1; break;
                    case 0x2Bu: mnem = "v_ldexp_f32_e32"; break;
                    default: break;
                }
                if (pass == 1)
                {
                    if (op == 0x25u && src0 == 10u && vsrc1 == 0u)
                        st->HasAddS10V0 = 1;
                    if (op == 0x25u && src0 == 11u && vsrc1 == 3u)
                        st->HasAddS11V3 = 1;
                    track_v(st, vdst, 1u);
                    track_v(st, vsrc1, 1u);
                    if (src0 >= 256u) track_v(st, src0 - 256u, 1u);
                    else track_s(st, src0, 1u);
                }
                if (mnem)
                {
                    fmt_vsrc(src0, inst_dws == 2u, lit, 0, 0, s0, sizeof(s0));
                    if (has_vcc_dst)
                        snprintf(line, sizeof(line), "%s v%u, vcc, %s, v%u", mnem, vdst, s0, vsrc1);
                    else if (has_vcc_src)
                        snprintf(line, sizeof(line), "%s v%u, %s, v%u, vcc", mnem, vdst, s0, vsrc1);
                    else
                        snprintf(line, sizeof(line), "%s v%u, %s, v%u", mnem, vdst, s0, vsrc1);
                }
                else
                {
                    snprintf(line, sizeof(line), "<unknown_vop2_0x%x>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 8. VOP3a: 1101 00.. (64-bit) */
            else if ((dw0 & 0xFC000000u) == 0xD0000000u && pc + 1u < dwords)
            {
                uint32_t dw1 = code[pc + 1u];
                uint32_t op = (dw0 >> 17) & 0x1FFu;
                uint32_t clamp = (dw0 >> 11) & 1u;
                uint32_t abs3 = (dw0 >> 8) & 7u;
                uint32_t vdst = dw0 & 0xFFu;
                uint32_t neg3 = (dw1 >> 29) & 7u;
                uint32_t src2 = (dw1 >> 18) & 0x1FFu;
                uint32_t src1 = (dw1 >> 9) & 0x1FFu;
                uint32_t src0 = dw1 & 0x1FFu;
                char dstr[32], s0[64], s1[64], s2[64];
                const char *mnem = NULL;
                int nsrcs = 2;
                int is_vopc = (op < 0x100u);
                inst_dws = 2u;

                switch (op)
                {
                    case 0x001u: mnem = "v_cmp_lt_f32_e64"; break;
                    case 0x002u: mnem = "v_cmp_eq_f32_e64"; break;
                    case 0x003u: mnem = "v_cmp_le_f32_e64"; break;
                    case 0x004u: mnem = "v_cmp_gt_f32_e64"; break;
                    case 0x005u: mnem = "v_cmp_lg_f32_e64"; break;
                    case 0x006u: mnem = "v_cmp_ge_f32_e64"; break;
                    case 0x007u: mnem = "v_cmp_o_f32_e64"; break;
                    case 0x008u: mnem = "v_cmp_u_f32_e64"; break;
                    case 0x00Du: mnem = "v_cmp_neq_f32_e64"; break;
                    case 0x081u: mnem = "v_cmp_lt_i32_e64"; break;
                    case 0x082u: mnem = "v_cmp_eq_i32_e64"; break;
                    case 0x083u: mnem = "v_cmp_le_i32_e64"; break;
                    case 0x084u: mnem = "v_cmp_gt_i32_e64"; break;
                    case 0x085u: mnem = "v_cmp_ne_i32_e64"; break;
                    case 0x086u: mnem = "v_cmp_ge_i32_e64"; break;
                    case 0x0C1u: mnem = "v_cmp_lt_u32_e64"; break;
                    case 0x0C2u: mnem = "v_cmp_eq_u32_e64"; break;
                    case 0x0C3u: mnem = "v_cmp_le_u32_e64"; break;
                    case 0x0C4u: mnem = "v_cmp_gt_u32_e64"; break;
                    case 0x0C5u: mnem = "v_cmp_ne_u32_e64"; break;
                    case 0x0C6u: mnem = "v_cmp_ge_u32_e64"; break;
                    case 0x100u: mnem = "v_cndmask_b32_e64"; nsrcs = 3; break;
                    case 0x103u: mnem = "v_add_f32_e64"; break;
                    case 0x104u: mnem = "v_sub_f32_e64"; break;
                    case 0x108u: mnem = "v_mul_f32_e64"; break;
                    case 0x10Fu: mnem = "v_min_f32_e64"; break;
                    case 0x110u: mnem = "v_max_f32_e64"; break;
                    case 0x122u: mnem = "v_bcnt_u32_b32_e64"; nsrcs = 2; break;
                    case 0x12Bu: mnem = "v_ldexp_f32_e64"; nsrcs = 2; break;
                    case 0x12Fu: mnem = "v_cvt_pkrtz_f16_f32_e64"; nsrcs = 2; break;
                    case 0x141u: mnem = "v_mad_f32"; nsrcs = 3; break;
                    case 0x144u: mnem = "v_cubeid_f32"; nsrcs = 3; break;
                    case 0x145u: mnem = "v_cubesc_f32"; nsrcs = 3; break;
                    case 0x146u: mnem = "v_cubetc_f32"; nsrcs = 3; break;
                    case 0x147u: mnem = "v_cubema_f32"; nsrcs = 3; break;
                    case 0x148u: mnem = "v_bfe_u32"; nsrcs = 3; break;
                    case 0x149u: mnem = "v_bfe_i32"; nsrcs = 3; break;
                    case 0x14Au: mnem = "v_bfi_b32"; nsrcs = 3; break;
                    case 0x14Bu: mnem = "v_fma_f32"; nsrcs = 3; break;
                    case 0x157u: mnem = "v_med3_f32"; nsrcs = 3; break;
                    case 0x158u: mnem = "v_med3_i32"; nsrcs = 3; break;
                    case 0x159u: mnem = "v_med3_u32"; nsrcs = 3; break;
                    case 0x169u: mnem = "v_mul_lo_u32"; nsrcs = 2; break;
                    case 0x16Au: mnem = "v_mul_hi_u32"; nsrcs = 2; break;
                    case 0x16Bu: mnem = "v_mul_lo_i32"; nsrcs = 2; break;
                    case 0x16Cu: mnem = "v_mul_hi_i32"; nsrcs = 2; break;
                    case 0x1AAu: mnem = "v_rcp_f32_e64"; nsrcs = 1; break;
                    default: break;
                }
                if (pass == 1)
                {
                    if (is_vopc) track_s(st, vdst, 2u);
                    else track_v(st, vdst, 1u);
                    if (src0 >= 256u) track_v(st, src0 - 256u, 1u); else track_s(st, src0, 1u);
                    if (nsrcs >= 2)
                    {
                        if (src1 >= 256u) track_v(st, src1 - 256u, 1u); else track_s(st, src1, 1u);
                    }
                    if (nsrcs == 3)
                    {
                        if (src2 >= 256u) track_v(st, src2 - 256u, 1u); else track_s(st, src2, 1u);
                    }
                }
                if (mnem)
                {
                    if (is_vopc) fmt_ssrc(vdst, 1, 0, 0u, dstr, sizeof(dstr));
                    else snprintf(dstr, sizeof(dstr), "v%u", vdst);
                    fmt_vsrc(src0, 0, 0u, (abs3 & 1u) != 0u, (neg3 & 1u) != 0u, s0, sizeof(s0));
                    fmt_vsrc(src1, 0, 0u, (abs3 & 2u) != 0u, (neg3 & 2u) != 0u, s1, sizeof(s1));
                    if (nsrcs == 3)
                    {
                        if (op == 0x100u)
                            fmt_ssrc(src2, 1, 0, 0u, s2, sizeof(s2));
                        else
                            fmt_vsrc(src2, 0, 0u, (abs3 & 4u) != 0u, (neg3 & 4u) != 0u, s2, sizeof(s2));
                        snprintf(line, sizeof(line), "%s %s, %s, %s, %s%s",
                                 mnem, dstr, s0, s1, s2, clamp ? " clamp" : "");
                    }
                    else if (nsrcs == 1)
                    {
                        snprintf(line, sizeof(line), "%s %s, %s%s",
                                 mnem, dstr, s0, clamp ? " clamp" : "");
                    }
                    else
                    {
                        snprintf(line, sizeof(line), "%s %s, %s, %s%s",
                                 mnem, dstr, s0, s1, clamp ? " clamp" : "");
                    }
                }
                else
                {
                    snprintf(line, sizeof(line), "<unknown_vop3_0x%x>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 9. DS: 1101 10.. (64-bit) */
            else if ((dw0 & 0xFC000000u) == 0xD8000000u && pc + 1u < dwords)
            {
                uint32_t dw1 = code[pc + 1u];
                uint32_t op = (dw0 >> 18) & 0xFFu;
                uint32_t off = dw0 & 0xFFFFu;
                uint32_t vdst = (dw1 >> 24) & 0xFFu;
                uint32_t addr = dw1 & 0xFFu;
                inst_dws = 2u;

                if (op == 0x35u)
                {
                    if (pass == 1)
                    {
                        st->DsSwizzleCount++;
                        track_v(st, vdst, 1u);
                        track_v(st, addr, 1u);
                    }
                    snprintf(line, sizeof(line), "ds_swizzle_b32 v%u, v%u offset:0x%x", vdst, addr, off);
                }
                else
                {
                    snprintf(line, sizeof(line), "<unknown_ds_0x%x>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 10. MUBUF: 1110 00.. (64-bit) */
            else if ((dw0 & 0xFC000000u) == 0xE0000000u && pc + 1u < dwords)
            {
                uint32_t dw1 = code[pc + 1u];
                uint32_t op = (dw0 >> 18) & 0x7Fu;
                uint32_t glc = (dw0 >> 14) & 1u;
                uint32_t idxen = (dw0 >> 13) & 1u;
                uint32_t offen = (dw0 >> 12) & 1u;
                uint32_t imm_off = dw0 & 0xFFFu;
                uint32_t soff = (dw1 >> 24) & 0xFFu;
                uint32_t srsrc = ((dw1 >> 16) & 0x1Fu) << 2;
                uint32_t vdata = (dw1 >> 8) & 0xFFu;
                uint32_t vaddr = dw1 & 0xFFu;
                uint32_t dcnt = 1u;
                uint32_t acnt = idxen + offen;
                const char *mnem = NULL;
                char vd[32], va[32], so[32], mods[64];
                inst_dws = 2u;
                switch (op)
                {
                    case 0x03u: mnem = "buffer_load_format_xyzw"; dcnt = 4u; break;
                    case 0x0Cu: mnem = "buffer_load_dword"; dcnt = 1u; break;
                    case 0x0Du: mnem = "buffer_load_dwordx2"; dcnt = 2u; break;
                    case 0x0Eu: mnem = "buffer_load_dwordx4"; dcnt = 4u; break;
                    case 0x0Fu: mnem = "buffer_load_dwordx3"; dcnt = 3u; break;
                    default: break;
                }
                if (pass == 1)
                {
                    track_v(st, vdata, dcnt);
                    if (acnt > 0u) track_v(st, vaddr, acnt);
                    track_s(st, srsrc, 4u);
                }
                if (mnem)
                {
                    fmt_reg_range('v', vdata, dcnt, vd, sizeof(vd));
                    if (acnt > 0u) fmt_reg_range('v', vaddr, acnt, va, sizeof(va));
                    else           snprintf(va, sizeof(va), "off");
                    fmt_ssrc(soff, 0, 0, 0u, so, sizeof(so));
                    mods[0] = '\0';
                    if (idxen) strncat(mods, " idxen", sizeof(mods) - strlen(mods) - 1u);
                    if (offen) strncat(mods, " offen", sizeof(mods) - strlen(mods) - 1u);
                    if (imm_off != 0u)
                    {
                        char obuf[24];
                        snprintf(obuf, sizeof(obuf), " offset:%u", imm_off);
                        strncat(mods, obuf, sizeof(mods) - strlen(mods) - 1u);
                    }
                    if (glc) strncat(mods, " glc", sizeof(mods) - strlen(mods) - 1u);
                    snprintf(line, sizeof(line), "%s %s, %s, s[%u:%u], %s%s",
                             mnem, vd, va, srsrc, srsrc + 3u, so, mods);
                }
                else
                {
                    snprintf(line, sizeof(line), "<unknown_mubuf_0x%x>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 11. MIMG: 1111 00.. (64-bit) */
            else if ((dw0 & 0xFC000000u) == 0xF0000000u && pc + 1u < dwords)
            {
                uint32_t dw1 = code[pc + 1u];
                uint32_t op = (dw0 >> 18) & 0x7Fu;
                uint32_t da = (dw0 >> 14) & 1u;
                uint32_t glc = (dw0 >> 13) & 1u;
                uint32_t unrm = (dw0 >> 12) & 1u;
                uint32_t dmask = (dw0 >> 8) & 0xFu;
                uint32_t ssamp = ((dw1 >> 21) & 0x1Fu) << 2;
                uint32_t srsrc = ((dw1 >> 16) & 0x1Fu) << 2;
                uint32_t vdata = (dw1 >> 8) & 0xFFu;
                uint32_t vaddr = dw1 & 0xFFu;
                uint32_t dcnt = popcount4(dmask);
                uint32_t acnt = 2u;
                const char *mnem = NULL;
                char vd[32], va[32];
                int has_samp = 1;
                inst_dws = 2u;

                switch (op)
                {
                    case 0x00u: mnem = "image_load"; has_samp = 0; acnt = da ? 4u : 2u; break;
                    case 0x01u: mnem = "image_load_mip"; has_samp = 0; acnt = 4u; break;
                    case 0x20u: mnem = "image_sample"; acnt = da ? 4u : 2u; break;
                    case 0x22u: mnem = "image_sample_d"; acnt = 8u; break;
                    case 0x24u: mnem = "image_sample_l"; acnt = 4u; break;
                    case 0x25u: mnem = "image_sample_b"; acnt = 4u; break;
                    case 0x27u: mnem = "image_sample_lz"; acnt = da ? 4u : 2u; break;
                    case 0x28u: mnem = "image_sample_c"; acnt = 4u; break;
                    case 0x2Au: mnem = "image_sample_c_d"; acnt = 8u; break;
                    case 0x2Cu: mnem = "image_sample_c_l"; acnt = 4u; break;
                    case 0x2Du: mnem = "image_sample_c_b"; acnt = 4u; break;
                    case 0x2Fu: mnem = "image_sample_c_lz"; acnt = 4u; break;
                    case 0x30u: mnem = "image_sample_o"; acnt = 4u; break;
                    case 0x32u: mnem = "image_sample_d_o"; acnt = 8u; break;
                    case 0x34u: mnem = "image_sample_l_o"; acnt = 4u; break;
                    case 0x35u: mnem = "image_sample_b_o"; acnt = 4u; break;
                    case 0x37u: mnem = "image_sample_lz_o"; acnt = 4u; break;
                    case 0x38u: mnem = "image_sample_c_o"; acnt = 4u; break;
                    case 0x3Au: mnem = "image_sample_c_d_o"; acnt = 8u; break;
                    case 0x3Cu: mnem = "image_sample_c_l_o"; acnt = 8u; break;
                    case 0x3Du: mnem = "image_sample_c_b_o"; acnt = 8u; break;
                    case 0x3Fu: mnem = "image_sample_c_lz_o"; acnt = 4u; break;
                    default: break;
                }
                if (pass == 1)
                {
                    st->MimgCount++;
                    if (op == 0x27u && unrm)
                        st->MimgUnnormalizedLzCount++;
                    if (op == 0x2Au || op == 0x2Du || op == 0x3Au || op == 0x3Du)
                        st->MimgCmpExplicitCount++;
                    track_v(st, vdata, dcnt);
                    track_v(st, vaddr, 1u);
                    track_s(st, srsrc, 8u);
                    if (has_samp) track_s(st, ssamp, 4u);
                }
                if (mnem)
                {
                    fmt_reg_range('v', vdata, dcnt, vd, sizeof(vd));
                    fmt_reg_range('v', vaddr, acnt, va, sizeof(va));
                    if (has_samp)
                        snprintf(line, sizeof(line), "%s %s, %s, s[%u:%u], s[%u:%u] dmask:0x%x%s%s%s",
                                 mnem, vd, va, srsrc, srsrc + 7u, ssamp, ssamp + 3u,
                                 dmask, unrm ? " unorm" : "", glc ? " glc" : "", da ? " da" : "");
                    else
                        snprintf(line, sizeof(line), "%s %s, %s, s[%u:%u] dmask:0x%x%s%s%s",
                                 mnem, vd, va, srsrc, srsrc + 7u,
                                 dmask, unrm ? " unorm" : "", glc ? " glc" : "", da ? " da" : "");
                }
                else
                {
                    snprintf(line, sizeof(line), "<unknown_mimg_0x%x>", op);
                    if (pass == 1) st->UnknownCount++;
                }
            }
            /* 12. EXP: 1111 10.. (64-bit) */
            else if ((dw0 & 0xFC000000u) == 0xF8000000u && pc + 1u < dwords)
            {
                uint32_t dw1 = code[pc + 1u];
                uint32_t vm = (dw0 >> 12) & 1u;
                uint32_t compr = (dw0 >> 10) & 1u;
                uint32_t done = (dw0 >> 11) & 1u;
                uint32_t tgt = (dw0 >> 4) & 0x3Fu;
                uint32_t en = dw0 & 0xFu;
                uint32_t v0 = dw1 & 0xFFu;
                uint32_t v1 = (dw1 >> 8) & 0xFFu;
                uint32_t v2 = (dw1 >> 16) & 0xFFu;
                uint32_t v3 = (dw1 >> 24) & 0xFFu;
                char tstr[32], c0[16], c1[16], c2[16], c3[16];
                inst_dws = 2u;

                if (tgt < 8u) snprintf(tstr, sizeof(tstr), "mrt%u", tgt);
                else if (tgt == 8u) snprintf(tstr, sizeof(tstr), "mrtz");
                else if (tgt == 9u) snprintf(tstr, sizeof(tstr), "null");
                else if (tgt >= 12u && tgt <= 15u) snprintf(tstr, sizeof(tstr), "pos%u", tgt - 12u);
                else if (tgt >= 32u && tgt < 64u) snprintf(tstr, sizeof(tstr), "param%u", tgt - 32u);
                else snprintf(tstr, sizeof(tstr), "<bad_exp_%u>", tgt);

                if (pass == 1)
                {
                    if (!st->HasFirstExp)
                    {
                        st->HasFirstExp = 1;
                        st->FirstExpPc = pc;
                    }
                    if (en & (compr ? 3u : 1u)) track_v(st, v0, 1u);
                    if (en & (compr ? 12u : 2u)) track_v(st, v1, 1u);
                    if (!compr && (en & 4u)) track_v(st, v2, 1u);
                    if (!compr && (en & 8u)) track_v(st, v3, 1u);
                    if (tgt == 0u && compr) st->HasExpMrt0Compr = 1;
                    if (tgt == 12u)
                    {
                        st->HasExpPos0 = 1;
                        if (done) st->HasExpPos0Done = 1;
                        if (vm) st->HasExpPos0Vm = 1;
                    }
                    if (tgt < 8u)
                    {
                        st->ExpMrtMask |= (1u << tgt);
                        if (done && vm) st->HasExpMrtDoneVm = 1;
                    }
                    if (tgt == 8u && vm)
                    {
                        st->HasExpMrtz = 1;
                        if (done) st->HasExpMrtzDoneVm = 1;
                    }
                    if (tgt == 9u && done && vm && en == 0u)
                        st->HasExpNullDoneVm = 1;
                    if (tgt >= 32u && tgt < 64u)
                    {
                        st->ExpParamMask |= (1u << (tgt - 32u));
                        if (done) st->HasExpParamDone = 1;
                    }
                }

                if (en & 1u) snprintf(c0, sizeof(c0), "v%u", v0); else snprintf(c0, sizeof(c0), "off");
                if (en & 2u) snprintf(c1, sizeof(c1), "v%u", compr ? v0 : v1); else snprintf(c1, sizeof(c1), "off");
                if (en & 4u) snprintf(c2, sizeof(c2), "v%u", compr ? v1 : v2); else snprintf(c2, sizeof(c2), "off");
                if (en & 8u) snprintf(c3, sizeof(c3), "v%u", compr ? v1 : v3); else snprintf(c3, sizeof(c3), "off");
                snprintf(line, sizeof(line), "exp %s %s, %s, %s, %s%s%s%s",
                         tstr, c0, c1, c2, c3, done ? " done" : "", compr ? " compr" : "", vm ? " vm" : "");
            }
            else
            {
                snprintf(line, sizeof(line), "<unknown_0x%08x>", dw0);
                if (pass == 1) st->UnknownCount++;
            }

            if (pass == 1)
            {
                st->InstCount++;
                fprintf(asm_out, "\t%s\n", line);
            }
            pc += inst_dws;
        }
    }

    free(is_inst_start);
    free(is_label);
    return 0;
}

/* ============================================================================
 * ELF64 `.text` Extractor for llvm-mc Bit-Exact Round-Trip Verification
 * ============================================================================ */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

static int
verify_stage_llvm_mc(const char *tag, const GLSL_GCN_STAGE_OUT *st_out, VERIFY_STATS *st)
{
    const char *asm_path = "/tmp/ps4_glsl_gcn_verify.s";
    const char *obj_path = "/tmp/ps4_glsl_gcn_verify.o";
    FILE *f;
    char cmd[512];
    long fsize;
    uint8_t *buf;
    uint64_t shoff, shstr_off, shstr_sz;
    uint16_t shentsize, shnum, shstrndx, i;
    int matched = 0;

    if (!st_out->Code || st_out->CodeDwords == 0u || st_out->CodeBytes != st_out->CodeDwords * 4u)
    {
        fprintf(stderr, "FAIL [%s]: empty or inconsistent code buffer (%u dwords, %u bytes)\n",
                tag, (unsigned)st_out->CodeDwords, (unsigned)st_out->CodeBytes);
        return -1;
    }

    f = fopen(asm_path, "wb");
    if (!f)
    {
        fprintf(stderr, "FAIL [%s]: cannot open %s\n", tag, asm_path);
        return -1;
    }
    disassemble_gcn11(st_out->Code, st_out->CodeDwords, f, st);
    fclose(f);

    if (st->UnknownCount != 0u)
    {
        fprintf(stderr, "FAIL [%s]: %u unknown GCN 1.1 instruction(s) emitted!\n",
                tag, st->UnknownCount);
        return -1;
    }
    if (!st->HasEndpgm)
    {
        fprintf(stderr, "FAIL [%s]: shader does not terminate with s_endpgm!\n", tag);
        return -1;
    }
    if (st->BadBranchTargets != 0u)
    {
        fprintf(stderr, "FAIL [%s]: %u bad branch target(s)!\n", tag, st->BadBranchTargets);
        return -1;
    }
    if (st->MisalignedDescCount != 0u)
    {
        fprintf(stderr, "FAIL [%s]: %u misaligned SMRD descriptor(s)!\n", tag, st->MisalignedDescCount);
        return -1;
    }
    if (st->MaxVgprSeen >= st_out->NumVgprs)
    {
        fprintf(stderr, "FAIL [%s]: MaxVgprSeen=%u >= NumVgprs=%u!\n",
                tag, st->MaxVgprSeen, (unsigned)st_out->NumVgprs);
        return -1;
    }
    if (st->MaxSgprSeen >= st_out->NumSgprs)
    {
        fprintf(stderr, "FAIL [%s]: MaxSgprSeen=%u >= NumSgprs=%u!\n",
                tag, st->MaxSgprSeen, (unsigned)st_out->NumSgprs);
        return -1;
    }

    snprintf(cmd, sizeof(cmd),
             "/usr/bin/llvm-mc -triple=amdgcn-- -mcpu=bonaire -filetype=obj %s -o %s",
             asm_path, obj_path);
    if (system(cmd) != 0)
    {
        fprintf(stderr, "FAIL [%s]: llvm-mc failed to assemble %s!\n", tag, asm_path);
        return -1;
    }

    f = fopen(obj_path, "rb");
    if (!f)
    {
        fprintf(stderr, "FAIL [%s]: cannot open %s\n", tag, obj_path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (uint8_t *)malloc((size_t)fsize);
    if (!buf || fread(buf, 1, (size_t)fsize, f) != (size_t)fsize)
    {
        fclose(f);
        free(buf);
        return -1;
    }
    fclose(f);
    remove(obj_path);
    remove(asm_path);

    if (fsize < 64 || memcmp(buf, "\x7f""ELF", 4) != 0 || buf[4] != 2)
    {
        fprintf(stderr, "FAIL [%s]: invalid ELF64 from llvm-mc\n", tag);
        free(buf);
        return -1;
    }

    shoff     = rd64(buf + 40);
    shentsize = rd16(buf + 58);
    shnum     = rd16(buf + 60);
    shstrndx  = rd16(buf + 62);
    shstr_off = rd64(buf + shoff + (uint64_t)shstrndx * shentsize + 24);
    shstr_sz  = rd64(buf + shoff + (uint64_t)shstrndx * shentsize + 32);

    for (i = 0; i < shnum; ++i)
    {
        const uint8_t *sh = buf + shoff + (uint64_t)i * shentsize;
        uint32_t name_off = rd32(sh + 0);
        uint64_t sec_off  = rd64(sh + 24);
        uint64_t sec_sz   = rd64(sh + 32);
        if (name_off < shstr_sz && strcmp((const char *)(buf + shstr_off + name_off), ".text") == 0)
        {
            if (sec_sz != st_out->CodeBytes)
            {
                fprintf(stderr, "FAIL [%s]: llvm-mc .text size %llu != compiled %u bytes\n",
                        tag, (unsigned long long)sec_sz, (unsigned)st_out->CodeBytes);
                free(buf);
                return -1;
            }
            if (memcmp(buf + sec_off, st_out->Code, st_out->CodeBytes) != 0)
            {
                uint32_t d;
                const uint32_t *llvm_dw = (const uint32_t *)(buf + sec_off);
                for (d = 0; d < st_out->CodeDwords; ++d)
                {
                    if (llvm_dw[d] != st_out->Code[d])
                    {
                        fprintf(stderr,
                                "FAIL [%s]: bit mismatch at dword %u: ours=0x%08x vs llvm-mc=0x%08x (prev=0x%08x)\n",
                                tag, d, st_out->Code[d], llvm_dw[d], d > 0u ? st_out->Code[d - 1u] : 0u);
                        break;
                    }
                }
                free(buf);
                return -1;
            }
            matched = 1;
            break;
        }
    }

    free(buf);
    if (!matched)
    {
        fprintf(stderr, "FAIL [%s]: no .text section in llvm-mc ELF\n", tag);
        return -1;
    }
    return 0;
}

static int g_pass_count = 0;
static int g_fail_count = 0;

static int
compile_and_verify_program(const char *name,
                           const char *vs_src,
                           const char *ps_src,
                           const GLSL_GCN_EXPLICIT_ATTRIB *bindings,
                           uint32_t binding_count,
                           GLSL_GCN_PROGRAM_OUT *out_prog,
                           VERIFY_STATS *out_vs_st,
                           VERIFY_STATS *out_ps_st)
{
    GLSL_GCN_LINK_INPUT inp;
    char vs_tag[128], ps_tag[128];
    VERIFY_STATS vs_st, ps_st;
    uint32_t i;

    memset(&inp, 0, sizeof(inp));
    inp.VsSource = vs_src;
    inp.FsSource = ps_src;
    inp.ExplicitAttribCount = binding_count;
    for (i = 0; i < binding_count && i < GLSL_GCN_MAX_ATTRIBS; ++i)
        inp.ExplicitAttribs[i] = bindings[i];

    memset(out_prog, 0, sizeof(*out_prog));

    if (!GlslGcnLinkProgram(&inp, out_prog))
    {
        fprintf(stderr, "FAIL [%s]: GlslGcnLinkProgram failed: %s\n", name, out_prog->ErrorLog);
        g_fail_count++;
        return -1;
    }

    snprintf(vs_tag, sizeof(vs_tag), "%s/VS", name);
    snprintf(ps_tag, sizeof(ps_tag), "%s/PS", name);

    if (verify_stage_llvm_mc(vs_tag, &out_prog->Vs, &vs_st) != 0)
    {
        GlslGcnFreeProgram(out_prog);
        g_fail_count++;
        return -1;
    }
    if (verify_stage_llvm_mc(ps_tag, &out_prog->Ps, &ps_st) != 0)
    {
        GlslGcnFreeProgram(out_prog);
        g_fail_count++;
        return -1;
    }

    /* Core CIK VS/PS ABI invariants */
    if (!vs_st.HasExpPos0 || !vs_st.HasExpPos0Done || vs_st.HasExpPos0Vm)
    {
        fprintf(stderr, "FAIL [%s/VS]: invalid pos0 export (pos0=%d done=%d vm=%d)\n",
                name, vs_st.HasExpPos0, vs_st.HasExpPos0Done, vs_st.HasExpPos0Vm);
        GlslGcnFreeProgram(out_prog);
        g_fail_count++;
        return -1;
    }
    if (vs_st.HasExpParamDone)
    {
        fprintf(stderr, "FAIL [%s/VS]: param export must NOT set DONE=1!\n", name);
        GlslGcnFreeProgram(out_prog);
        g_fail_count++;
        return -1;
    }
    if (out_prog->Ps.ParamCount > 0u && !ps_st.HasMovM0S16)
    {
        fprintf(stderr, "FAIL [%s/PS]: ParamCount=%u but missing s_mov_b32 m0, s16!\n",
                name, (unsigned)out_prog->Ps.ParamCount);
        GlslGcnFreeProgram(out_prog);
        g_fail_count++;
        return -1;
    }
    if (!ps_st.HasExpMrtDoneVm && !ps_st.HasExpMrtzDoneVm)
    {
        fprintf(stderr, "FAIL [%s/PS]: missing DONE+VM MRT/MRTZ export!\n", name);
        GlslGcnFreeProgram(out_prog);
        g_fail_count++;
        return -1;
    }
    if (ps_st.HasWqmExec && ps_st.HasVinterp && ps_st.WqmPc > ps_st.FirstVinterpPc)
    {
        fprintf(stderr, "FAIL [%s/PS]: WQM enabled AFTER first v_interp_*!\n", name);
        GlslGcnFreeProgram(out_prog);
        g_fail_count++;
        return -1;
    }
    if (ps_st.HasWqmExec && (!ps_st.HasRestoreExec || ps_st.LastRestoreExecPc > ps_st.FirstExpPc))
    {
        fprintf(stderr, "FAIL [%s/PS]: WQM shader missing EXEC restore before export!\n", name);
        GlslGcnFreeProgram(out_prog);
        g_fail_count++;
        return -1;
    }

    if (out_vs_st) *out_vs_st = vs_st;
    if (out_ps_st) *out_ps_st = ps_st;

    printf("PASS [%-28s] VS:%4u inst (%2uV/%2uS) PS:%4u inst (%2uV/%2uS) params=%u cb0=%uB [llvm-mc BIT-EXACT]\n",
           name,
           vs_st.InstCount, (unsigned)out_prog->Vs.NumVgprs, (unsigned)out_prog->Vs.NumSgprs,
           ps_st.InstCount, (unsigned)out_prog->Ps.NumVgprs, (unsigned)out_prog->Ps.NumSgprs,
           (unsigned)out_prog->Ps.ParamCount, (unsigned)out_prog->Cb0Bytes);
    g_pass_count++;
    return 0;
}

#define CHECK(name, cond, msg) \
    do { if (!(cond)) { fprintf(stderr, "FAIL [%s]: %s\n", (name), (msg)); g_fail_count++; GlslGcnFreeProgram(&prog); return; } } while (0)

/* ============================================================================
 * Test Cases
 * ============================================================================ */

/* 1. Basic Core 3.30 MVP + vertex color */
static void test_core330_mvp_color(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec3 aPos;\n"
        "layout(location = 1) in vec4 aColor;\n"
        "uniform mat4 uMvp;\n"
        "out vec4 vColor;\n"
        "void main() {\n"
        "    vColor = aColor;\n"
        "    gl_Position = uMvp * vec4(aPos, 1.0);\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in vec4 vColor;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    FragColor = vColor;\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("core330_mvp_color", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("core330_mvp_color", prog.AttribCount == 2u, "expected 2 attribs");
    CHECK("core330_mvp_color", prog.Ps.ParamCount == 1u, "expected 1 param");
    CHECK("core330_mvp_color", (prog.Vs.UsedCbMask & 1u) != 0u, "VS must use CB0");
    CHECK("core330_mvp_color", (prog.Vs.UsedVbMask & 1u) != 0u, "VS must use VB0");
    CHECK("core330_mvp_color", prog.Cb0Bytes >= 64u, "CB0 must hold mat4 uMvp");
    CHECK("core330_mvp_color", vs_st.HasAddS10V0, "VS must compute v0 + s10");
    CHECK("core330_mvp_color",
          ps_st.VinterpChannels[0][0][0] == 0xfu && ps_st.VinterpChannels[1][1][0] == 0xfu,
          "both perspective phases must read all four color channels from parameter 0");
    GlslGcnFreeProgram(&prog);
}

/* 2. Textured quad with sampler2D + tint uniform */
static void test_core330_textured_quad(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec2 aPos;\n"
        "layout(location = 1) in vec2 aUv;\n"
        "out vec2 vUv;\n"
        "void main() {\n"
        "    vUv = aUv;\n"
        "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in vec2 vUv;\n"
        "uniform sampler2D uTex;\n"
        "uniform vec4 uTint;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    FragColor = texture(uTex, vUv) * uTint;\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("core330_textured_quad", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("core330_textured_quad", (prog.Ps.UsedSrvMask & 1u) != 0u, "PS must use SRV0");
    CHECK("core330_textured_quad", (prog.Ps.UsedSamplerMask & 1u) != 0u, "PS must use Sampler0");
    CHECK("core330_textured_quad", ps_st.HasWqmExec, "texture() requires WQM");
    CHECK("core330_textured_quad", ps_st.MimgCount >= 1u, "expected MIMG sample");
    GlslGcnFreeProgram(&prog);
}

/* 3. Multi-sampler: 2D + Cube + 3D + 2DArray + Shadow + textureSize/texelFetch/Lod/Grad/Proj/Offset */
static void test_core330_all_samplers(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec3 aPos;\n"
        "out vec3 vDir;\n"
        "void main() {\n"
        "    vDir = aPos;\n"
        "    gl_Position = vec4(aPos, 1.0);\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in vec3 vDir;\n"
        "uniform sampler2D uTex2D;\n"
        "uniform samplerCube uCube;\n"
        "uniform sampler3D uVol;\n"
        "uniform sampler2DArray uArr;\n"
        "uniform sampler2DShadow uShad;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    ivec2 sz = textureSize(uTex2D, 0);\n"
        "    vec4 a = texelFetch(uTex2D, ivec2(1, 2) % max(sz, ivec2(1)), 0);\n"
        "    vec4 b = textureLod(uTex2D, vDir.xy, 1.0);\n"
        "    vec4 c = textureGrad(uTex2D, vDir.xy, vec2(0.01, 0.0), vec2(0.0, 0.01));\n"
        "    vec4 d = textureProj(uTex2D, vec3(vDir.xy, 2.0));\n"
        "    vec4 e = textureOffset(uTex2D, vDir.xy, ivec2(1, -1));\n"
        "    vec4 f = texture(uCube, normalize(vDir));\n"
        "    vec4 g = texture(uVol, vDir);\n"
        "    vec4 h = texelFetch(uArr, ivec3(0, 0, 1), 0);\n"
        "    float sh = texture(uShad, vec3(vDir.xy, 0.5));\n"
        "    FragColor = (a + b + c + d + e + f + g + h) * sh;\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("core330_all_samplers", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("core330_all_samplers", prog.Ps.UsedSrvMask == 0x1Fu, "expected 5 SRV slots");
    CHECK("core330_all_samplers", prog.Ps.UsedSamplerMask == 0x0Fu, "expected all 4 HW Sampler slots (SAMP0..SAMP3)");
    CHECK("core330_all_samplers", prog.DrawSamplerIndex[3] == 0u && prog.DrawSamplerIndex[4] == 4u,
          "unfiltered array fetch leaves a descriptor free for the shadow sampler");
    CHECK("core330_all_samplers", prog.SamplerCount == 5u, "expected 5 sampler uniforms");
    CHECK("core330_all_samplers", ps_st.MimgCount >= 9u, "expected >= 9 MIMG ops");
    GlslGcnFreeProgram(&prog);
}

static void test_vertex_image_sampling(void)
{
    const char *vs =
        "#version 150\nin vec4 position; out vec4 tint;\n"
        "uniform sampler2D image; uniform sampler3D volume;\n"
        "uniform sampler2DRect rect;\n"
        "void main() {\n"
        "  tint = texture(image, vec2(0.25)) + textureOffset(image, vec2(0.25), ivec2(1));\n"
        "  tint += textureLod(volume, vec3(0.75), 0.0);\n"
        "  tint += texture(rect, vec2(2.5, 0.5));\n"
        "  gl_Position = position;\n"
        "}\n";
    const char *ps = "#version 150\nin vec4 tint; out vec4 color; void main() { color = tint; }\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("vertex_image_sampling", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("vertex_image_sampling", prog.Vs.UsedSrvMask == 7u && prog.Vs.UsedSamplerMask == 7u &&
          vs_st.MimgCount == 4u && !vs_st.HasWqmExec, "VS uses image descriptors without pixel quads");
    CHECK("vertex_image_sampling", vs_st.MimgUnnormalizedLzCount == 1u,
          "VS rectangle sample uses unnormalized coordinates and no derivatives");
    GlslGcnFreeProgram(&prog);
}

static void test_buffer_samplers(void)
{
    const char *vs =
        "#version 150\nin vec4 position; uniform isamplerBuffer s;\n"
        "void main() { gl_Position = position + vec4(texelFetch(s, textureSize(s) - 1)); }\n";
    const char *ps =
        "#version 150\n"
        "uniform samplerBuffer f;\n"
        "uniform isamplerBuffer s;\n"
        "uniform usamplerBuffer u;\n"
        "out vec4 color;\n"
        "void main() {\n"
        "  int i = textureSize(f) - 1;\n"
        "  vec4 a = texelFetch(f, i);\n"
        "  ivec4 b = texelFetch(s, i);\n"
        "  uvec4 c = texelFetch(u, i);\n"
        "  color = a + vec4(float(b.x < 0)) + vec4(c & uvec4(0xffu));\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("buffer_samplers", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("buffer_samplers", prog.Ps.UsedSrvMask == 7u && prog.Ps.UsedSamplerMask == 0u,
          "buffer samplers use typed SRVs but no filtering samplers");
    CHECK("buffer_samplers", prog.Vs.UsedSrvMask == 1u && prog.Vs.UsedSamplerMask == 0u,
          "the vertex stage reads the buffer from the shared draw SRV table");
    CHECK("buffer_samplers", ps_st.MimgCount == 0u, "expected MUBUF, not MIMG");
    GlslGcnFreeProgram(&prog);
}

static void test_sampler1d(int array)
{
    const char *name = array ? "sampler1d_array" : "sampler1d";
    const char *vs = array ?
        "#version 150\nin vec4 position; out vec4 tint; uniform sampler1DArray image;\n"
        "void main() { gl_Position = position; tint = textureOffset(image, vec2(0.125, 1.0), 1); }\n" :
        "#version 150\nin vec4 position; out vec4 tint; uniform sampler1D image;\n"
        "void main() { gl_Position = position; tint = textureOffset(image, 0.125, 1); }\n";
    const char *ps = array ?
        "#version 150\nin vec4 tint; out vec4 color; uniform sampler1DArray image;\n"
        "void main() { color = tint + texelFetchOffset(image, textureSize(image, 0) - ivec2(2, 1), 0, 1); }\n" :
        "#version 150\nin vec4 tint; out vec4 color; uniform sampler1D image;\n"
        "void main() { color = tint + texelFetch(image, textureSize(image, 0) - 1, 0); }\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;

    if (compile_and_verify_program(name, vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK(name, prog.UniformCount == 1u && prog.Uniforms[0].GlType == (array ? 0x8DC0u : 0x8B5Du) &&
          prog.Uniforms[0].SamplerDim == (array ? GLSL_SAMPLER_1D_ARRAY : GLSL_SAMPLER_1D),
          "shared texture uniform reflects the exact sampler target");
    CHECK(name, vs_st.MimgCount == 1u && ps_st.MimgCount == 1u &&
          prog.Vs.UsedSrvMask == prog.Ps.UsedSrvMask,
          "vertex and fragment image fetches address the same resource");
    GlslGcnFreeProgram(&prog);
}

static void test_sampler_cube(void)
{
    const char *name = "sampler_cube";
    const char *vs =
        "#version 150\nin vec4 position; out vec4 tint; uniform samplerCube image;\n"
        "void main() { gl_Position = position; tint = textureLod(image, position.xyz, 0.0); }\n";
    const char *ps =
        "#version 150\nin vec4 tint; out vec4 color; uniform samplerCube image; uniform vec3 dir;\n"
        "void main() { color = tint + textureGrad(image, dir, dir * 64.0, vec3(0.0)); }\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;

    if (compile_and_verify_program(name, vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK(name, prog.UniformCount == 2u && prog.Uniforms[0].GlType == 0x8B60u &&
          prog.Uniforms[0].SamplerDim == GLSL_SAMPLER_CUBE,
          "shared texture uniform reflects a cube sampler");
    CHECK(name, vs_st.MimgCount == 1u && ps_st.MimgCount == 1u &&
          prog.Vs.UsedSrvMask == prog.Ps.UsedSrvMask,
          "vertex LOD and fragment gradients address the same cube resource");
    GlslGcnFreeProgram(&prog);
}

static void test_shadow_sampling_operands(void)
{
    const char *name = "shadow_sampling_operands";
    const char *vs =
        "#version 150\nin vec4 position; void main(){gl_Position=position;}\n";
    const char *ps =
        "#version 150\nout vec4 color; uniform sampler2DShadow image; uniform vec4 p;\n"
        "void main(){ vec2 dx=vec2(0.125,0), dy=vec2(0,0.125);"
        "color=vec4(textureGrad(image,p.xyz,dx,dy),"
        "textureProjGradOffset(image,p,dx,dy,ivec2(1,-1)),"
        "texture(image,p.xyz,1.0),textureOffset(image,p.xyz,ivec2(-1,1),2.0)); }\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;

    if (compile_and_verify_program(name, vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK(name, ps_st.MimgCount == 4u && ps_st.MimgCmpExplicitCount == 4u,
          "comparison instructions must use all explicit gradients and bias operands");
    GlslGcnFreeProgram(&prog);
}

/* 4. UBO std140 (both instanced and uninstanced) + dynamic array indexing */
static void test_core330_ubo_std140(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec3 aPos;\n"
        "layout(std140) uniform CameraBlock {\n"
        "    mat4 view;\n"
        "    mat4 proj;\n"
        "    vec4 weights[4];\n"
        "} uCam;\n"
        "layout(std140) uniform GlobalBlock {\n"
        "    vec4 uOffset;\n"
        "    int uIdx;\n"
        "};\n"
        "out vec4 vW;\n"
        "void main() {\n"
        "    vW = uCam.weights[uIdx] + uOffset;\n"
        "    gl_Position = uCam.proj * (uCam.view * vec4(aPos, 1.0));\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in vec4 vW;\n"
        "out vec4 FragColor;\n"
        "void main() { FragColor = vW; }\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("core330_ubo_std140", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("core330_ubo_std140", prog.UboCount == 2u, "expected 2 UBOs");
    CHECK("core330_ubo_std140", (prog.Vs.UsedCbMask & ((1u << 1) | (1u << 2))) == 0x6u, "VS must use CB1 & CB2");
    GlslGcnFreeProgram(&prog);
}

/* 5. Control flow: if/else, for, while, do-while, switch, break, continue, early return */
static void test_core330_control_flow(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec3 aPos;\n"
        "out vec3 vP;\n"
        "void main() { vP = aPos; gl_Position = vec4(aPos, 1.0); }\n";
    const char *ps =
        "#version 330 core\n"
        "in vec3 vP;\n"
        "uniform int uMode;\n"
        "out vec4 FragColor;\n"
        "float helper(float x, inout float acc, out float sq) {\n"
        "    sq = x * x;\n"
        "    if (x < 0.0) { acc -= x; return 0.25; }\n"
        "    acc += x;\n"
        "    return x;\n"
        "}\n"
        "void main() {\n"
        "    float acc = 0.0;\n"
        "    float sq = 0.0;\n"
        "    for (int i = 0; i < 6; ++i) {\n"
        "        if (i == 2) continue;\n"
        "        if (i == 5) break;\n"
        "        acc += helper(vP.x + float(i) * 0.1, acc, sq);\n"
        "    }\n"
        "    int k = 0;\n"
        "    while (k < 3) { acc += 0.05; k++; }\n"
        "    do { acc *= 0.99; k--; } while (k > 0);\n"
        "    switch (uMode) {\n"
        "        case 0: acc += 0.1; break;\n"
        "        case 1: acc += 0.2;\n"
        "        case 2: acc += 0.3; break;\n"
        "        default: acc = 1.0; break;\n"
        "    }\n"
        "    FragColor = vec4(acc, sq, vP.z, 1.0);\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("core330_control_flow", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("core330_control_flow", ps_st.BranchCount >= 6u, "expected structured branches");
    GlslGcnFreeProgram(&prog);
}

/* 6. Discard + WQM + dFdx / dFdy / fwidth */
static void test_core330_discard_derivs(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec2 aPos;\n"
        "out vec2 vUv;\n"
        "void main() { vUv = aPos * 0.5 + 0.5; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
    const char *ps =
        "#version 330 core\n"
        "in vec2 vUv;\n"
        "uniform sampler2D uTex;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    vec4 t = texture(uTex, vUv);\n"
        "    vec2 dx = dFdx(vUv);\n"
        "    vec2 dy = dFdy(vUv);\n"
        "    float fw = fwidth(t.r);\n"
        "    if (t.a < 0.5) discard;\n"
        "    FragColor = vec4(t.rgb + vec3(dx.x, dy.y, fw), 1.0);\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("core330_discard_derivs", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("core330_discard_derivs", prog.Ps.UsesKill, "UsesKill must be TRUE");
    CHECK("core330_discard_derivs", ps_st.HasWqmExec, "dFdx/texture requires WQM");
    CHECK("core330_discard_derivs", ps_st.DsSwizzleCount >= 6u, "expected ds_swizzle_b32 for dFdx/dFdy/fwidth");
    CHECK("core330_discard_derivs", ps_st.HasDiscardKill, "expected discard live-mask update");
    GlslGcnFreeProgram(&prog);
}

/* 7. gl_FragCoord + gl_FrontFacing + gl_FragDepth + MRTs (layout location 0..2) */
static void test_core330_mrt_depth_builtins(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec3 aPos;\n"
        "out vec3 vPos;\n"
        "void main() { vPos = aPos; gl_Position = vec4(aPos, 1.0); }\n";
    const char *ps =
        "#version 330 core\n"
        "in vec3 vPos;\n"
        "layout(location = 0) out vec4 outAlbedo;\n"
        "layout(location = 1) out vec4 outNormal;\n"
        "layout(location = 2) out vec4 outExtra;\n"
        "void main() {\n"
        "    float side = gl_FrontFacing ? 1.0 : -1.0;\n"
        "    outAlbedo = vec4(gl_FragCoord.xy * 0.001, gl_FragCoord.z, gl_FragCoord.w);\n"
        "    outNormal = vec4(normalize(vPos) * side, 1.0);\n"
        "    outExtra  = vec4(side, 0.5, 0.25, 1.0);\n"
        "    gl_FragDepth = clamp(gl_FragCoord.z * 0.5 + 0.25, 0.0, 1.0);\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("core330_mrt_depth_builtins", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("core330_mrt_depth_builtins", prog.Ps.UsesDepthOut, "UsesDepthOut must be TRUE");
    CHECK("core330_mrt_depth_builtins", prog.FragCoordParamsOffset != 0xFFFFFFFFu, "FragCoordParamsOffset must be allocated");
    CHECK("core330_mrt_depth_builtins", (prog.Ps.UsedCbMask & 1u) != 0u, "gl_FragCoord must mark PS CB0 used");
    CHECK("core330_mrt_depth_builtins", (prog.Ps.PsInputEna & (1u << 8)) != 0u, "POS_X_FLOAT must be enabled");
    CHECK("core330_mrt_depth_builtins", (prog.Ps.PsInputEna & (1u << 12)) != 0u, "FRONT_FACE must be enabled");
    CHECK("core330_mrt_depth_builtins", ps_st.HasExpMrtz, "expected mrtz depth export");
    CHECK("core330_mrt_depth_builtins", ps_st.ExpMrtMask == 0x7u, "expected mrt0..mrt2 exports");
    GlslGcnFreeProgram(&prog);
}

static void test_frag_output_bindings(void)
{
    const char *name = "frag_output_bindings";
    GLSL_GCN_FRAG_BINDING bindings[] = {{"pair[0]", 3}, {"pinned", 6}, {"unused", 0}, {"missing", 7}};
    GLSL_GCN_LINK_INPUT in = {0};
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS ps;

    in.VsSource = "#version 330 core\nvoid main() { gl_Position = vec4(0.0); }\n";
    in.FsSource = "#version 330 core\nout vec4 implicitColor; out vec3 pair[2];\n"
                  "layout(location=0) out vec4 pinned; out vec4 unused;\n"
                  "void main() { implicitColor=vec4(0.5); pair[0]=vec3(0.25);"
                  "pair[1]=vec3(0.75); pinned=vec4(1.0); }\n";
    in.FragBindingCount = sizeof(bindings) / sizeof(bindings[0]);
    in.FragBindings = bindings;
    if (!GlslGcnLinkProgram(&in, &prog))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, prog.ErrorLog);
        g_fail_count++;
        return;
    }

    CHECK(name, verify_stage_llvm_mc(name, &prog.Ps, &ps) == 0, "PS export encoding failed");
    CHECK(name, ps.ExpMrtMask == 0x0Fu && prog.Ps.ColorExportMask == 0x1Bu,
          "shader must pack four EXP targets while preserving CB slots 0, 1, 3, 4");
    CHECK(name, prog.FragOutputCount == 3u &&
          strcmp(prog.FragOutputs[0].Name, "implicitColor") == 0 && prog.FragOutputs[0].Location == 1u &&
          strcmp(prog.FragOutputs[1].Name, "pair") == 0 && prog.FragOutputs[1].Location == 3u &&
          prog.FragOutputs[1].ArraySize == 2u &&
          strcmp(prog.FragOutputs[2].Name, "pinned") == 0 && prog.FragOutputs[2].Location == 0u,
          "explicit layout and array must reserve slots before implicit allocation; ignore unused bindings");
    GlslGcnFreeProgram(&prog);

    bindings[0].Location = 0;
    CHECK(name, !GlslGcnLinkProgram(&in, &prog) &&
          strstr(prog.ErrorLog, "overlapping fragment outputs"), "overlapping outputs must fail link");
    bindings[0].Location = 7;
    CHECK(name, !GlslGcnLinkProgram(&in, &prog) &&
          strstr(prog.ErrorLog, "exceeds the draw buffer range"), "array crossing last slot must fail link");

    bindings[0].Location = 3;
    in.FragExportLimit = 1;
    CHECK(name, GlslGcnLinkProgram(&in, &prog), "MRT0-only transport must still link named output ranges");
    CHECK(name, verify_stage_llvm_mc(name, &prog.Ps, &ps) == 0 &&
          ps.ExpMrtMask == 1u && ps.HasExpMrtDoneVm && prog.Ps.ColorExportMask == 1u &&
          prog.FragOutputCount == 3u &&
          prog.FragOutputs[1].Location == 3u, "transport must not expose unconfigured exports or change reflection");
    GlslGcnFreeProgram(&prog);

    in.FsSource = "#version 330 core\nlayout(location=3) out vec4 color;\n"
                  "void main() { color = vec4(1.0); }\n";
    CHECK(name, GlslGcnLinkProgram(&in, &prog), "shader writing only an unroutable color must still link");
    CHECK(name, verify_stage_llvm_mc(name, &prog.Ps, &ps) == 0 &&
          ps.ExpMrtMask == 0u && ps.HasExpNullDoneVm && prog.Ps.ColorExportMask == 0u,
          "unroutable exports must not write a color target");
    GlslGcnFreeProgram(&prog);

    in.FragBindingCount = 0;
    in.FragExportLimit = 0;
    in.FsSource = "#version 120\nvoid main() { gl_FragData[7] = vec4(0.75); }\n";
    CHECK(name, GlslGcnLinkProgram(&in, &prog), "legacy gl_FragData must link with a sparse color target");
    CHECK(name, verify_stage_llvm_mc(name, &prog.Ps, &ps) == 0 &&
          ps.ExpMrtMask == 1u && ps.HasExpMrtDoneVm && prog.Ps.ColorExportMask == 0x80u &&
          prog.FragOutputCount == 0u, "the only hardware EXP slot is 0, even when the only CB slot is 7");
    GlslGcnFreeProgram(&prog);

    in.FragBindingCount = 0;
    in.FragExportLimit = 0;
    in.FsSource = "#version 330 core\nout vec4 pair[2]; out vec4 triple[3];\n"
                  "layout(location=3) out vec4 pinned; layout(location=6) out vec4 other;\n"
                  "void main() { pair[0]=vec4(0.0); triple[0]=vec4(0.0); pinned=vec4(0.0); other=vec4(0.0); }\n";
    CHECK(name, GlslGcnLinkProgram(&in, &prog), "implicit arrays must fit around fragmented explicit locations");
    CHECK(name, prog.FragOutputCount == 4u && prog.FragOutputs[0].Location == 4u &&
          prog.FragOutputs[1].Location == 0u && verify_stage_llvm_mc(name, &prog.Ps, &ps) == 0 &&
          ps.ExpMrtMask == 0x7Fu, "a smaller array must not consume the only range for a larger one");
    GlslGcnFreeProgram(&prog);
    printf("PASS [%-28s] reflected ranges, collisions and exact MRT instructions\n", name);
    g_pass_count++;
}

/* 8. Interpolation qualifiers (flat, noperspective) + multi-slot varyings (mat3 + array) */
static void test_packed_mrt0(void)
{
    const char *name = "packed_mrt0";
    GLSL_GCN_LINK_INPUT in = {0};
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS ps;

    in.VsSource = "#version 150\nvoid main(){gl_Position=vec4(0.0);}";
    in.FsSource = "#version 150\nout vec4 c;void main(){c=vec4(.25,.5,.75,.5);gl_FragDepth=.25;}";
    in.FragExportLimit = 1u;
    in.FragPackMrt0 = 1u;
    CHECK(name, GlslGcnLinkProgram(&in, &prog), "could not link FP16 variant");
    CHECK(name, verify_stage_llvm_mc(name, &prog.Ps, &ps) == 0 &&
          prog.Ps.PackedMrt0 && prog.Ps.ColorExportMask == 1u &&
          ps.HasExpMrt0Compr && ps.HasExpMrtDoneVm && ps.HasExpMrtz && !ps.HasExpMrtzDoneVm,
          "expected nonfinal depth export and final compressed MRT0 export");
    GlslGcnFreeProgram(&prog);

    in.FragPackMrt0 = 0u;
    in.FragBuildBlendVariant = 1u;
    CHECK(name, GlslGcnLinkProgram(&in, &prog), "could not link baseline");
    CHECK(name, verify_stage_llvm_mc(name, &prog.Ps, &ps) == 0 &&
          !prog.Ps.PackedMrt0 && !ps.HasExpMrt0Compr && ps.HasExpMrtDoneVm,
          "baseline export must remain uncompressed");
    CHECK(name, verify_stage_llvm_mc(name, &prog.PsBlend, &ps) == 0 &&
          prog.PsBlend.PackedMrt0 && prog.PsBlend.ColorExportMask == 1u &&
          prog.PsBlend.PsInputEna == prog.Ps.PsInputEna && prog.PsBlend.UsesDepthOut == prog.Ps.UsesDepthOut &&
          ps.HasExpMrt0Compr && ps.HasExpMrtDoneVm,
          "linked blend variant must retain shader inputs and depth output");
    GlslGcnFreeProgram(&prog);

    in.FragPackMrt0 = 1u;
    in.FsSource = "#version 150\nout ivec4 c;void main(){c=ivec4(1,2,3,4);}";
    CHECK(name, !GlslGcnLinkProgram(&in, &prog) && strstr(prog.ErrorLog, "floating-point"),
          "integer output must not become an FP16 export");
    GlslGcnFreeProgram(&prog);
    in.FragPackMrt0 = 0u;
    CHECK(name, GlslGcnLinkProgram(&in, &prog) && !prog.PsBlend.Code,
          "integer baseline must not acquire an FP16 variant");
    GlslGcnFreeProgram(&prog);
    g_pass_count++;
}

static void test_core330_interp_multislot(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec3 aPos;\n"
        "layout(location = 1) in int aMatId;\n"
        "flat out int vMatId;\n"
        "noperspective out vec2 vScreen;\n"
        "out mat3 vTbn;\n"
        "out vec2 vCoords[2];\n"
        "void main() {\n"
        "    vMatId = aMatId;\n"
        "    vScreen = aPos.xy;\n"
        "    vTbn = mat3(1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0);\n"
        "    vCoords[0] = aPos.xy;\n"
        "    vCoords[1] = aPos.yz;\n"
        "    gl_Position = vec4(aPos, 1.0);\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "flat in int vMatId;\n"
        "noperspective in vec2 vScreen;\n"
        "in mat3 vTbn;\n"
        "in vec2 vCoords[2];\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    vec3 n = vTbn * vec3(vScreen, 1.0);\n"
        "    vec2 c = vCoords[0] + vCoords[1];\n"
        "    FragColor = vec4(n + vec3(c, float(vMatId)), 1.0);\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("core330_interp_multislot", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("core330_interp_multislot", prog.Ps.ParamCount == 7u, "expected 7 param slots (1+1+3+2)");
    CHECK("core330_interp_multislot", (prog.Ps.PsInputEna & (1u << 5)) != 0u, "LINEAR_CENTER_ENA must be set for noperspective");
    CHECK("core330_interp_multislot", ps_st.HasFlatInterp, "expected v_interp_mov_f32 for flat");
    CHECK("core330_interp_multislot", ps_st.VinterpChannels[2][2][0] == 0x1u,
          "flat interpolation must select P0 and read the first parameter");
    CHECK("core330_interp_multislot",
          ps_st.VinterpChannels[0][2][1] == 0x3u && ps_st.VinterpChannels[1][3][1] == 0x3u,
          "linear interpolation must use both linear barycentric registers on parameter 1");
    CHECK("core330_interp_multislot",
          ps_st.VinterpChannels[0][0][6] == 0x3u && ps_st.VinterpChannels[1][1][6] == 0x3u,
          "the last array element must use perspective interpolation on parameter 6");
    GlslGcnFreeProgram(&prog);
}

/* 9. gl_VertexID + gl_InstanceID */
static void test_core330_vertex_instance_id(void)
{
    const char *vs =
        "#version 330 core\n"
        "out vec4 vCol;\n"
        "void main() {\n"
        "    vec2 pts[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));\n"
        "    vec2 p = pts[gl_VertexID % 3];\n"
        "    vCol = vec4(float(gl_VertexID), float(gl_InstanceID), 0.5, 1.0);\n"
        "    gl_Position = vec4(p, 0.0, 1.0);\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in vec4 vCol;\n"
        "out vec4 FragColor;\n"
        "void main() { FragColor = vCol; }\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("core330_vertex_instance_id", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("core330_vertex_instance_id", prog.Vs.UsesVertexId, "UsesVertexId must be TRUE");
    CHECK("core330_vertex_instance_id", prog.Vs.UsesInstanceId, "UsesInstanceId must be TRUE");
    CHECK("core330_vertex_instance_id", vs_st.HasAddS11V3, "VS must compute s11 + v3 for InstanceID");
    GlslGcnFreeProgram(&prog);
}

/* 10. Comprehensive math, trig, hyperbolic, matrix, bitfield, and pack/unpack built-ins */
static void test_core330_math_matrix_bits(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec4 aPos;\n"
        "uniform mat4 uMat;\n"
        "uniform mat3 uMat3;\n"
        "out vec4 vOut;\n"
        "void main() {\n"
        "    mat4 inv4 = inverse(uMat);\n"
        "    mat3 inv3 = inverse(uMat3);\n"
        "    mat3 tr3 = transpose(inv3);\n"
        "    float d4 = determinant(uMat);\n"
        "    float d3 = determinant(tr3);\n"
        "    mat2 m2 = outerProduct(aPos.xy, aPos.zw);\n"
        "    float d2 = determinant(inverse(m2));\n"
        "    vec4 p = inv4 * aPos;\n"
        "    vOut = p + vec4(d4, d3, d2, 1.0);\n"
        "    gl_Position = uMat * aPos;\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in vec4 vOut;\n"
        "uniform uint uBits;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    float x = clamp(vOut.x, -0.9, 0.9);\n"
        "    float y = sin(x) + cos(x) + tan(x) + asin(x) + acos(x) + atan(x) + atan(x, 0.5);\n"
        "    float h = sinh(x) + cosh(x) + tanh(x) + asinh(x) + acosh(x + 2.0) + atanh(x);\n"
        "    float e = exp(x) + log(abs(x) + 1.0) + exp2(x) + log2(abs(x) + 1.0) + pow(abs(x) + 0.1, 2.2);\n"
        "    float s = smoothstep(0.0, 1.0, abs(x)) + step(0.5, x) + mix(0.0, 1.0, fract(x));\n"
        "    int ex;\n"
        "    float m = frexp(abs(x) + 0.5, ex);\n"
        "    float ld = ldexp(m, ex);\n"
        "    uint pk2 = packHalf2x16(vec2(x, y));\n"
        "    vec2 up2 = unpackHalf2x16(pk2);\n"
        "    uint pk4 = packUnorm4x8(clamp(vOut, 0.0, 1.0));\n"
        "    vec4 up4 = unpackUnorm4x8(pk4);\n"
        "    uint pk4s = packSnorm4x8(clamp(vOut, -1.0, 1.0));\n"
        "    vec4 up4s = unpackSnorm4x8(pk4s);\n"
        "    uint rev = bitfieldReverse(uBits);\n"
        "    uint ext = bitfieldExtract(rev, 4, 8);\n"
        "    uint ins = bitfieldInsert(uBits, ext, 8, 8);\n"
        "    int cnt = bitCount(ins) + findLSB(ins) + findMSB(ins);\n"
        "    bool anyBad = any(isnan(vOut)) || any(isinf(vOut));\n"
        "    vec3 rf = reflect(normalize(vOut.xyz), vec3(0.0, 1.0, 0.0));\n"
        "    vec3 rr = refract(normalize(vOut.xyz), vec3(0.0, 1.0, 0.0), 0.75);\n"
        "    FragColor = vec4(y + h + e + s + ld + up2.x + rf.x + rr.x, up4.y + up4s.z, float(cnt) * 0.01, anyBad ? 0.0 : 1.0);\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    if (compile_and_verify_program("core330_math_matrix_bits", vs, ps, NULL, 0, &prog, NULL, NULL) != 0)
        return;
    GlslGcnFreeProgram(&prog);
}

/* 11. Compatibility GLSL 1.20: gl_Vertex, gl_Normal, gl_MultiTexCoord0, ftransform, gl_FrontColor, gl_TexCoord, gl_FragColor, gl_DepthRange */
static void test_compat120_legacy(void)
{
    const char *vs =
        "#version 120\n"
        "void main() {\n"
        "    vec3 n = normalize(gl_NormalMatrix * gl_Normal);\n"
        "    float ndl = max(dot(n, vec3(0.0, 0.0, 1.0)), 0.1);\n"
        "    gl_FrontColor = vec4(gl_Color.rgb * ndl, gl_Color.a);\n"
        "    gl_TexCoord[0] = gl_TextureMatrix[0] * gl_MultiTexCoord0;\n"
        "    gl_Position = ftransform();\n"
        "}\n";
    const char *ps =
        "#version 120\n"
        "uniform sampler2D uDiffuse;\n"
        "void main() {\n"
        "    vec4 tex = texture2D(uDiffuse, gl_TexCoord[0].xy);\n"
        "    float z = (gl_FragCoord.z - gl_DepthRange.near) / max(gl_DepthRange.diff, 0.0001);\n"
        "    gl_FragColor = tex * gl_Color * vec4(1.0, 1.0, z, 1.0);\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    uint32_t i;
    int saw_mvp = 0, saw_nmat = 0, saw_tmat = 0, saw_dr = 0;
    if (compile_and_verify_program("compat120_legacy", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    for (i = 0; i < prog.UniformCount; ++i)
    {
        if (prog.Uniforms[i].BuiltIn == GLSL_BUILTIN_MVP_MATRIX) saw_mvp = 1;
        if (prog.Uniforms[i].BuiltIn == GLSL_BUILTIN_NORMAL_MATRIX) saw_nmat = 1;
        if (prog.Uniforms[i].BuiltIn == GLSL_BUILTIN_TEX_MATRIX_0) saw_tmat = 1;
        if (prog.Uniforms[i].BuiltIn == GLSL_BUILTIN_DEPTH_RANGE) saw_dr = 1;
    }
    CHECK("compat120_legacy", saw_mvp && saw_nmat && saw_tmat && saw_dr, "missing legacy built-in uniforms");
    CHECK("compat120_legacy", prog.AttribCount == 4u, "expected 4 legacy vertex attributes");
    GlslGcnFreeProgram(&prog);
}

/* 12. Compatibility GLSL 1.20 gl_FragData[0..1] + shadow2D */
static void test_compat120_fragdata_shadow(void)
{
    const char *vs =
        "#version 120\n"
        "varying vec3 vShadCoord;\n"
        "void main() {\n"
        "    vShadCoord = gl_Vertex.xyz * 0.5 + 0.5;\n"
        "    gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex;\n"
        "}\n";
    const char *ps =
        "#version 120\n"
        "varying vec3 vShadCoord;\n"
        "uniform sampler2DShadow uShadow;\n"
        "void main() {\n"
        "    vec4 s = shadow2D(uShadow, vShadCoord);\n"
        "    gl_FragData[0] = s;\n"
        "    gl_FragData[1] = vec4(1.0 - s.x, s.x, 0.0, 1.0);\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("compat120_fragdata_shadow", vs, ps, NULL, 0, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("compat120_fragdata_shadow", ps_st.ExpMrtMask == 0x3u, "expected mrt0 & mrt1 from gl_FragData[0..1]");
    GlslGcnFreeProgram(&prog);
}

/* 13. WineD3D-style GLSL 1.20 shader with pos_fixup, #extension, #define, sampler2DRect, BindAttribLocation */
static void test_wined3d_style(void)
{
    const char *vs =
        "#version 120\n"
        "#extension GL_ARB_texture_rectangle : enable\n"
        "#define VS_IN_COUNT 2\n"
        "uniform vec4 pos_fixup;\n"
        "uniform vec4 vc[8];\n"
        "attribute vec4 vs_in0;\n"
        "attribute vec4 vs_in1;\n"
        "varying vec4 ffp_varying_diffuse;\n"
        "varying vec4 ffp_varying_texcoord0;\n"
        "void main() {\n"
        "    vec4 R0;\n"
        "    R0.x = dot(vs_in0, vc[0]);\n"
        "    R0.y = dot(vs_in0, vc[1]);\n"
        "    R0.z = dot(vs_in0, vc[2]);\n"
        "    R0.w = dot(vs_in0, vc[3]);\n"
        "    ffp_varying_diffuse = vc[4];\n"
        "    ffp_varying_texcoord0 = vs_in1;\n"
        "    gl_Position.y = R0.y * pos_fixup.y;\n"
        "    gl_Position.xy = vec2(R0.x, gl_Position.y) + pos_fixup.zw * R0.ww;\n"
        "    gl_Position.z = R0.z * 2.0 - R0.w;\n"
        "    gl_Position.w = R0.w;\n"
        "}\n";
    const char *ps =
        "#version 120\n"
        "#extension GL_ARB_texture_rectangle : enable\n"
        "uniform sampler2DRect ps_sampler0;\n"
        "uniform vec4 pc[2];\n"
        "varying vec4 ffp_varying_diffuse;\n"
        "varying vec4 ffp_varying_texcoord0;\n"
        "void main() {\n"
        "    vec4 R0 = texture2DRect(ps_sampler0, ffp_varying_texcoord0.xy);\n"
        "    gl_FragData[0] = R0 * ffp_varying_diffuse + pc[0];\n"
        "}\n";
    GLSL_GCN_EXPLICIT_ATTRIB binds[2] = {
        { "vs_in0", 0 },
        { "vs_in1", 3 }
    };
    GLSL_GCN_PROGRAM_OUT prog;
    VERIFY_STATS vs_st, ps_st;
    if (compile_and_verify_program("wined3d_style", vs, ps, binds, 2, &prog, &vs_st, &ps_st) != 0)
        return;
    CHECK("wined3d_style", prog.AttribCount == 2u, "expected 2 attribs");
    CHECK("wined3d_style", prog.Attribs[0].Location == 0 && prog.Attribs[1].Location == 3, "BindAttribLocation mismatch");
    CHECK("wined3d_style", (prog.Ps.UsedSrvMask & 1u) != 0u, "PS sampler2DRect must use SRV0");
    GlslGcnFreeProgram(&prog);
}

/* 14. Named VS->PS interface block + struct uniform + nested struct local */
static void test_core330_iface_and_structs(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec3 aPos;\n"
        "layout(location = 1) in vec3 aNorm;\n"
        "struct Light {\n"
        "    vec3 dir;\n"
        "    vec3 color;\n"
        "    float intensity;\n"
        "};\n"
        "uniform Light uLight;\n"
        "out VS_OUT {\n"
        "    vec3 worldNorm;\n"
        "    vec3 lit;\n"
        "} vs_out;\n"
        "void main() {\n"
        "    vs_out.worldNorm = normalize(aNorm);\n"
        "    float ndl = max(dot(vs_out.worldNorm, normalize(uLight.dir)), 0.0);\n"
        "    vs_out.lit = uLight.color * (ndl * uLight.intensity);\n"
        "    gl_Position = vec4(aPos, 1.0);\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in VS_OUT {\n"
        "    vec3 worldNorm;\n"
        "    vec3 lit;\n"
        "} fs_in;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "    FragColor = vec4(fs_in.lit + abs(fs_in.worldNorm) * 0.1, 1.0);\n"
        "}\n";
    GLSL_GCN_PROGRAM_OUT prog;
    if (compile_and_verify_program("core330_iface_and_structs", vs, ps, NULL, 0, &prog, NULL, NULL) != 0)
        return;
    CHECK("core330_iface_and_structs", prog.Ps.ParamCount == 2u, "expected 2 interface block slots");
    CHECK("core330_iface_and_structs", prog.UniformCount == 3u, "expected 3 flattened struct uniform fields");
    GlslGcnFreeProgram(&prog);
}

/* 15. Dynamic indexing into uniform arrays, local arrays, vectors, and matrices */
static void test_core330_dynamic_indexing(void)
{
    const char *vs =
        "#version 330 core\n"
        "layout(location = 0) in vec4 aPos;\n"
        "layout(location = 1) in int aBone;\n"
        "uniform mat4 uBones[8];\n"
        "uniform vec4 uPalette[4];\n"
        "out vec4 vCol;\n"
        "void main() {\n"
        "    mat4 m = uBones[aBone & 7];\n"
        "    vec4 p = m * aPos;\n"
        "    float comp = p[aBone & 3];\n"
        "    float arr[4] = float[4](1.0, 2.0, 3.0, 4.0);\n"
        "    arr[aBone & 3] = comp;\n"
        "    vCol = uPalette[aBone & 3] + vec4(arr[(aBone + 1) & 3]);\n"
        "    gl_Position = p;\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in vec4 vCol;\n"
        "out vec4 FragColor;\n"
        "void main() { FragColor = vCol; }\n";
    GLSL_GCN_PROGRAM_OUT prog;
    if (compile_and_verify_program("core330_dynamic_indexing", vs, ps, NULL, 0, &prog, NULL, NULL) != 0)
        return;
    CHECK("core330_dynamic_indexing", prog.Cb0Bytes >= 8u * 64u + 4u * 16u, "CB0 size mismatch for arrays");
    GlslGcnFreeProgram(&prog);
}

/* 16. Preprocessor torture: nested #if/#elif/#ifdef/#ifndef/#undef, function-like macros, ##/line comments */
static void test_preprocessor_edge_cases(void)
{
    const char *vs =
        "#version 330 core\n"
        "#define SCALE(x, y) ((x) * (y))\n"
        "#define ENABLE_FOO 1\n"
        "#if defined(ENABLE_FOO) && (ENABLE_FOO == 1)\n"
        "  #define FACTOR 2.0\n"
        "#elif 0\n"
        "  #define FACTOR 99.0\n"
        "#else\n"
        "  #define FACTOR 0.5\n"
        "#endif\n"
        "#undef ENABLE_FOO\n"
        "#ifndef ENABLE_FOO\n"
        "  #define BIAS 0.25\n"
        "#endif\n"
        "layout(location = 0) in vec3 aPos;\n"
        "out float vVal;\n"
        "void main() {\n"
        "    vVal = SCALE(aPos.x, FACTOR) + BIAS;\n"
        "    gl_Position = vec4(aPos, 1.0);\n"
        "}\n";
    const char *ps =
        "#version 330 core\n"
        "in float vVal;\n"
        "out vec4 FragColor;\n"
        "void main() { FragColor = vec4(vVal, 0.0, 0.0, 1.0); }\n";
    GLSL_GCN_PROGRAM_OUT prog;
    if (compile_and_verify_program("preprocessor_edge_cases", vs, ps, NULL, 0, &prog, NULL, NULL) != 0)
        return;
    GlslGcnFreeProgram(&prog);
}

static void test_preprocessor_defined_token(void)
{
    const char *name = "preprocessor_defined_token";
    GLSL_GCN_LINK_INPUT inp = {0};
    GLSL_GCN_PROGRAM_OUT prog;

    inp.VsSource = "#version 330 core\nvoid main() { gl_Position = vec4(0.0); }\n";
    inp.FsSource =
        "#version 330 core\n"
        "#define color_defined 1\n"
        "#define defined_color 1\n"
        "#if defined(unset_color)\n"
        "#define COLOR inactive_color\n"
        "#elif color_defined && defined_color && defined(color_defined) && defined defined_color\n"
        "#define COLOR selected_color\n"
        "#else\n"
        "#define COLOR fallback_color\n"
        "#endif\n"
        "uniform vec4 COLOR;\n"
        "out vec4 c;\n"
        "void main() { c = COLOR; }\n";

    if (!GlslGcnLinkProgram(&inp, &prog))
    {
        fprintf(stderr, "FAIL [%s]: %s\n", name, prog.ErrorLog);
        g_fail_count++;
    }
    else if (prog.UniformCount != 1u || strcmp(prog.Uniforms[0].Name, "selected_color") != 0)
    {
        fprintf(stderr, "FAIL [%s]: expected selected_color, got %u uniform(s), first '%s'\n",
                name, prog.UniformCount, prog.Uniforms[0].Name);
        g_fail_count++;
    }
    else
    {
        printf("PASS [%-28s] reflected the correct conditional uniform\n", name);
        g_pass_count++;
    }
    GlslGcnFreeProgram(&prog);
}

static void test_preprocessor_bitwise(void)
{
    const char *name = "preprocessor_bitwise";
    const char *vs = "#version 330 core\nvoid main() { gl_Position = vec4(0.0); }\n";
    const char *ps =
        "#version 330 core\n"
        "#define FLAGS 5\n"
        "#if (0 | FLAGS & 7) == 5 && (FLAGS ^ 1 & 1) == 4 && (3 ^ 1 == 1) == 2\n"
        "#define COLOR selected_color\n"
        "#else\n"
        "#define COLOR fallback_color\n"
        "#endif\n"
        "uniform vec4 COLOR;\n"
        "out vec4 c;\n"
        "void main() { c = COLOR; }\n";
    GLSL_GCN_PROGRAM_OUT prog;

    if (compile_and_verify_program(name, vs, ps, NULL, 0, &prog, NULL, NULL) != 0)
        return;
    CHECK(name, prog.UniformCount == 1u && strcmp(prog.Uniforms[0].Name, "selected_color") == 0,
          "wrong branch for bitwise preprocessor operators");
    GlslGcnFreeProgram(&prog);
}

static void test_core330_unsigned_octal(void)
{
    const char *name = "core330_unsigned_octal";
    GLSL_GCN_LINK_INPUT inp = {0};
    GLSL_GCN_PROGRAM_OUT expected, prog;

    inp.VsSource = "#version 330 core\nvoid main() { gl_Position = vec4(0.0); }\n";
    inp.FsSource = "#version 330 core\nout vec4 c;\n"
                   "void main() { c = vec4(uvec4(0u, 8u, 15u, 16u)); }\n";
    if (!GlslGcnLinkProgram(&inp, &expected))
    {
        fprintf(stderr, "FAIL [%s]: decimal reference failed: %s\n", name, expected.ErrorLog);
        g_fail_count++;
        return;
    }

    inp.FsSource = "#version 330 core\nout vec4 c;\n"
                   "void main() { c = vec4(uvec4(00u, 010u, 017U, 0x10u)); }\n";
    if (!GlslGcnLinkProgram(&inp, &prog))
    {
        fprintf(stderr, "FAIL [%s]: octal/hex shader failed: %s\n", name, prog.ErrorLog);
        g_fail_count++;
    }
    else if (!prog.Ps.CodeBytes || prog.Ps.CodeBytes != expected.Ps.CodeBytes ||
             memcmp(prog.Ps.Code, expected.Ps.Code, prog.Ps.CodeBytes) != 0)
    {
        fprintf(stderr, "FAIL [%s]: octal/hex constants differ from their decimal equivalents\n", name);
        g_fail_count++;
    }
    else
    {
        printf("PASS [%-28s] identical PS code for equivalent integer constants\n", name);
        g_pass_count++;
    }
    GlslGcnFreeProgram(&prog);
    GlslGcnFreeProgram(&expected);
}

/* 17. Negative tests: invalid shaders must fail cleanly without leaking/crashing */
static void test_negative_cases(void)
{
    GLSL_GCN_LINK_INPUT inp;
    GLSL_GCN_PROGRAM_OUT prog;
    const char *good_vs = "#version 330 core\nvoid main() { gl_Position = vec4(0.0); }\n";
    const char *good_ps = "#version 330 core\nout vec4 c; void main() { c = vec4(1.0); }\n";

    /* 17a: Syntax error */
    memset(&inp, 0, sizeof(inp));
    inp.VsSource = "#version 330 core\nvoid main( { }\n";
    inp.FsSource = good_ps;
    if (GlslGcnLinkProgram(&inp, &prog))
    {
        fprintf(stderr, "FAIL [neg_syntax]: unexpectedly succeeded\n");
        GlslGcnFreeProgram(&prog);
        g_fail_count++;
        return;
    }

    /* 17b: Missing main() */
    memset(&inp, 0, sizeof(inp));
    inp.VsSource = "#version 330 core\nvoid helper() {}\n";
    inp.FsSource = good_ps;
    if (GlslGcnLinkProgram(&inp, &prog))
    {
        fprintf(stderr, "FAIL [neg_no_main]: unexpectedly succeeded\n");
        GlslGcnFreeProgram(&prog);
        g_fail_count++;
        return;
    }

    /* 17c: Texture bias overload is fragment-only. */
    memset(&inp, 0, sizeof(inp));
    inp.VsSource = "#version 330 core\nuniform sampler2D uS; void main() { gl_Position = texture(uS, vec2(0.0), 1.0); }\n";
    inp.FsSource = good_ps;
    if (GlslGcnLinkProgram(&inp, &prog))
    {
        fprintf(stderr, "FAIL [neg_vs_sampler]: unexpectedly succeeded\n");
        GlslGcnFreeProgram(&prog);
        g_fail_count++;
        return;
    }

    /* 17d: NULL source */
    memset(&inp, 0, sizeof(inp));
    inp.VsSource = NULL;
    inp.FsSource = good_ps;
    if (GlslGcnLinkProgram(&inp, &prog))
    {
        fprintf(stderr, "FAIL [neg_null_vs]: unexpectedly succeeded\n");
        GlslGcnFreeProgram(&prog);
        g_fail_count++;
        return;
    }
    memset(&inp, 0, sizeof(inp));
    inp.VsSource = good_vs;
    inp.FsSource = NULL;
    if (GlslGcnLinkProgram(&inp, &prog))
    {
        fprintf(stderr, "FAIL [neg_null_ps]: unexpectedly succeeded\n");
        GlslGcnFreeProgram(&prog);
        g_fail_count++;
        return;
    }

    inp.VsSource = good_vs;
    inp.FsSource = "#version 330 core\nout vec4 c; void main() { c = vec4(float(08u)); }\n";
    if (GlslGcnLinkProgram(&inp, &prog) ||
        strncmp(prog.ErrorLog, "FS parse error:", sizeof("FS parse error:") - 1) != 0)
    {
        fprintf(stderr, "FAIL [neg_invalid_octal_digit]: expected a fragment parser error, got '%s'\n",
                prog.ErrorLog);
        GlslGcnFreeProgram(&prog);
        g_fail_count++;
        return;
    }

    inp.FsSource = "#version 150\nuniform samplerBuffer b; out vec4 c;"
                   "void main() { c = texelFetch(b, 1, 0); }\n";
    if (GlslGcnLinkProgram(&inp, &prog) ||
        strstr(prog.ErrorLog, "invalid 'texelFetch' overload for a buffer sampler") == NULL)
    {
        fprintf(stderr, "FAIL [neg_buffer_sampler_lod]: unexpected result '%s'\n", prog.ErrorLog);
        GlslGcnFreeProgram(&prog);
        g_fail_count++;
        return;
    }

    inp.VsSource = "#version 150\nuniform sampler2D vertexImage;\n"
                   "void main() { gl_Position = texture(vertexImage, vec2(0)); }\n";
    inp.FsSource = "#version 150\nuniform sampler2D fragmentImages[4]; out vec4 c;\n"
                   "void main() { c = texture(fragmentImages[0], vec2(0)) +"
                   "texture(fragmentImages[1], vec2(0)) + texture(fragmentImages[2], vec2(0)) +"
                   "texture(fragmentImages[3], vec2(0)); }\n";
    if (GlslGcnLinkProgram(&inp, &prog) ||
        strstr(prog.ErrorLog, "independent filtering samplers") == NULL)
    {
        fprintf(stderr, "FAIL [neg_draw_samplers]: unexpected result '%s'\n", prog.ErrorLog);
        GlslGcnFreeProgram(&prog);
        g_fail_count++;
        return;
    }

    printf("PASS [%-28s] 8 negative tests rejected cleanly\n", "negative_error_handling");
    g_pass_count++;
}

static void test_shader_syntax(void)
{
    const char *invalid = "#version 150\nvec4 shade() { return vec4(1.0; }\n";
    const char *directed = "#version 150\n#if 1\n#error required feature disabled\n#endif\n"
                           "vec4 shade() { return vec4(1.0); }\n";
    const char *invalid_macro = "#version 150\n#define VALUE(a,) (a)\n"
                                "vec4 shade() { return vec4(1.0); }\n";
    const char *helper = "#version 150\n#if 0\n#error skipped\nvec4 shade() { return vec4(1.0; }\n#endif\n"
                         "vec4 shade() { return vec4(1.0); }\n";
    char log[256];

    if (GlslGcnValidateShaderSyntax(invalid, 0, log, sizeof(log)) ||
        !strstr(log, "GLSL line 2: expected ')'"))
    {
        fprintf(stderr, "FAIL [shader_syntax]: invalid helper diagnostic: '%s'\n", log);
        g_fail_count++;
        return;
    }
    if (GlslGcnValidateShaderSyntax(directed, 0, log, sizeof(log)) ||
        !strstr(log, "GLSL line 3: #error required feature disabled"))
    {
        fprintf(stderr, "FAIL [shader_syntax]: active #error diagnostic: '%s'\n", log);
        g_fail_count++;
        return;
    }
    if (GlslGcnValidateShaderSyntax(invalid_macro, 0, log, sizeof(log)) ||
        !strstr(log, "GLSL line 2: invalid macro parameter list"))
    {
        fprintf(stderr, "FAIL [shader_syntax]: malformed macro diagnostic: '%s'\n", log);
        g_fail_count++;
        return;
    }
    if (!GlslGcnValidateShaderSyntax(helper, 0, log, sizeof(log)) || log[0] != '\0')
    {
        fprintf(stderr, "FAIL [shader_syntax]: valid helper diagnostic: '%s'\n", log);
        g_fail_count++;
        return;
    }
    printf("PASS [%-28s] checks a shader object without a main or a link\n", "shader_syntax");
    g_pass_count++;
}

static void test_main_signature(void)
{
    const char *name = "main_signature";
    const char *nonvoid = "#version 150\nfloat main() { return 0.0; }";
    const char *parameter = "#version 150\nvoid main(float inputValue) {}";
    const char *duplicate = "#version 150\nvoid main() {} void main(void) {}";
    const char *prototype = "#version 150\nvoid main(void); void main() {}";
    GLSL_GCN_LINK_INPUT in = {0};
    GLSL_GCN_PROGRAM_OUT prog = {0};
    char log[256];

    CHECK(name, !GlslGcnValidateShaderSyntax(nonvoid, 0, log, sizeof(log)) &&
          strstr(log, "main must return void"), "non-void main was accepted");
    CHECK(name, !GlslGcnValidateShaderSyntax(parameter, 0, log, sizeof(log)) &&
          strstr(log, "take no parameters"), "main parameter was accepted");
    CHECK(name, GlslGcnValidateShaderSyntax(prototype, 0, log, sizeof(log)),
          "prototype counts as a second entry point");

    in.VsSource = "#version 150\nvoid main(void) { gl_Position = vec4(0.0); }";
    in.FsSource = duplicate;
    CHECK(name, !GlslGcnLinkProgram(&in, &prog) && strstr(prog.ErrorLog, "multiple definitions of main"),
          "link silently chose one of two stage entry points");
    GlslGcnFreeProgram(&prog);
    g_pass_count++;
}

static void test_jump_statements(void)
{
    static const struct
    {
        const char *source;
        const char *error;
    } cases[] = {
        {"#version 150\nvoid helper() { if (true) return 1.0; }",
         "void function cannot return a value"},
        {"#version 150\nfloat helper() { if (true) return; return 1.0; }",
         "non-void function must return a value"},
        {"#version 150\nfloat helper() { return 1.0; } void main() { return; }", NULL},
        {"#version 150\nvoid helper() { while (false) {} if (true) break; }",
         "break requires an enclosing loop or switch"},
        {"#version 150\nvoid helper() { switch (1) { case 1: continue; } }",
         "continue requires an enclosing loop"},
        {"#version 150\nvoid main() { for (int i=0;i<2;i++) switch(i) { case 0: continue; default: break; }"
         " while (false) continue; do { break; } while (false); }", NULL}
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char log[256];
        int ok = GlslGcnValidateShaderSyntax(cases[i].source, 0, log, sizeof(log));
        if (cases[i].error ? ok || !strstr(log, cases[i].error) : !ok || log[0])
        {
            fprintf(stderr, "FAIL [jump_statements/%zu]: unexpected compile result: %d '%s'\n", i, ok, log);
            g_fail_count++;
            return;
        }
    }
    g_pass_count++;
}

static void test_caller_locals_are_not_visible(void)
{
    GLSL_GCN_LINK_INPUT in = {0};
    GLSL_GCN_PROGRAM_OUT prog = {0};
    in.VsSource = "#version 150\nvoid main() { gl_Position = vec4(0.0); }";
    in.FsSource =
        "#version 150\nout vec4 c; float helper() { return localValue; }"
        "void main() { float localValue = 0.5; c = vec4(helper()); }";
    CHECK("function_scope", !GlslGcnLinkProgram(&in, &prog) &&
          strstr(prog.ErrorLog, "undeclared identifier 'localValue'"),
          "callee silently captured a caller's local");
    GlslGcnFreeProgram(&prog);
    g_pass_count++;
}

static void test_initializer_scope(void)
{
    GLSL_GCN_LINK_INPUT in = {0};
    GLSL_GCN_PROGRAM_OUT prog = {0};
    in.VsSource = "#version 150\nvoid main() { gl_Position = vec4(0.0); }";
    in.FsSource =
        "#version 150\nout vec4 c;"
        "void main() { float x = x; c = vec4(x); }";
    CHECK("initializer_scope", !GlslGcnLinkProgram(&in, &prog) &&
          strstr(prog.ErrorLog, "undeclared identifier 'x'"),
          "initializer saw a variable that is not yet in scope");
    GlslGcnFreeProgram(&prog);
    g_pass_count++;
}

static void test_control_flow_scope(void)
{
    static const char *const sources[] = {
        "#version 150\nout vec4 c; void main() { if (true) int x = 1; else c = vec4(x); }",
        "#version 150\nout vec4 c; void main() { for (int i = 0; i < 1; i += x) int x = 1; c = vec4(1); }",
        "#version 150\nout vec4 c; void main() { while (false) int x = 1; c = vec4(x); }",
        "#version 150\nout vec4 c; void main() { do int x = 1; while (false); c = vec4(x); }",
        "#version 150\nout vec4 c; void main() { switch (0) { case 0: int x = 1; } c = vec4(x); }",
    };
    for (unsigned i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i)
    {
        GLSL_GCN_LINK_INPUT in = {0};
        GLSL_GCN_PROGRAM_OUT prog = {0};
        in.VsSource = "#version 150\nvoid main() { gl_Position = vec4(0.0); }";
        in.FsSource = sources[i];
        int rejected = !GlslGcnLinkProgram(&in, &prog) &&
                       strstr(prog.ErrorLog, "undeclared identifier 'x'") != NULL;
        GlslGcnFreeProgram(&prog);
        CHECK("control_flow_scope", rejected, "control-flow body leaked a local declaration");
    }
    g_pass_count++;
}

static void test_control_flow_types(void)
{
    static const struct { const char *source; const char *error; } cases[] = {
        {"#version 150\nvoid main() { if (1) {} }", "if condition must be a scalar bool"},
        {"#version 150\nvoid main() { for (; 0u;) {} }", "for condition must be a scalar bool"},
        {"#version 150\nvoid main() { while (bvec2(false)) {} }", "while condition must be a scalar bool"},
        {"#version 150\nvoid main() { do {} while (0.0); }", "do-while condition must be a scalar bool"},
        {"#version 150\nvoid main() { float x = 1 ? 0.0 : 1.0; }", "ternary condition must be a scalar bool"},
        {"#version 150\nvoid main() { switch (1.0) { case 1: break; } }", "switch selector must be a scalar integer"},
        {"#version 150\nvoid main() { switch (ivec2(1)) { case 1: break; } }", "switch selector must be a scalar integer"},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        GLSL_GCN_LINK_INPUT in = {0};
        GLSL_GCN_PROGRAM_OUT prog = {0};
        in.VsSource = "#version 150\nvoid main() { gl_Position = vec4(0.0); }";
        in.FsSource = cases[i].source;
        int rejected = !GlslGcnLinkProgram(&in, &prog) &&
                       strstr(prog.ErrorLog, cases[i].error) != NULL;
        GlslGcnFreeProgram(&prog);
        CHECK("control_flow_types", rejected, cases[i].error);
    }
    g_pass_count++;
}

static void test_return_types(void)
{
    static const struct { const char *source; int valid; } cases[] = {
        {"out vec4 c; vec2 f() { return vec2(0.25); }"
         "void main() { c = vec4(f(), 0, 1); }", 1},
        {"out vec4 c; vec2 f() { return ivec2(1); }"
         "void main() { c = vec4(f(), 0, 1); }", 1},
        {"out vec4 c; vec2 f() { return 0.25; }"
         "void main() { c = vec4(f(), 0, 1); }", 0},
        {"out vec4 c; float f() { return vec2(0.25); }"
         "void main() { c = vec4(f()); }", 0},
        {"out vec4 c; float f() { return true; }"
         "void main() { c = vec4(f()); }", 0},
        {"struct A { float x; }; struct B { float x; };"
         "A f() { return B(1.0); } out vec4 c;"
         "void main() { A a = f(); c = vec4(a.x); }", 0},
        {"struct A { float x; }; A f() { return A(1.0); } out vec4 c;"
         "void main() { A a = f(); c = vec4(a.x); }", 1},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[512];
        GLSL_GCN_LINK_INPUT in = {0};
        GLSL_GCN_PROGRAM_OUT prog = {0};
        snprintf(source, sizeof(source), "#version 150\n%s", cases[i].source);
        in.VsSource = "#version 150\nvoid main() { gl_Position = vec4(0.0); }";
        in.FsSource = source;
        int linked = GlslGcnLinkProgram(&in, &prog);
        int pass = cases[i].valid ? linked :
                   !linked && strstr(prog.ErrorLog, "return expression type does not match");
        if (!pass)
            fprintf(stderr, "return types case %u: link=%d '%s'\n", i, linked, prog.ErrorLog);
        GlslGcnFreeProgram(&prog);
        CHECK("return_types", pass, cases[i].source);
    }
    g_pass_count++;
}

static void test_user_overload_resolution(void)
{
    static const struct { const char *source, *error; } cases[] = {
        {"float f(float x) { return x; } void main() { float x = f(true); }",
         "no matching overload"},
        {"float f(vec2 x) { return x.x; } void main() { float x = f(1.0); }",
         "no matching overload"},
        {"float f(float x, int y) { return x; } float f(int x, float y) { return y; }"
         "void main() { float x = f(1, 1); }", "ambiguous overload"},
        {"float f(float x, int y) { return x; } float f(int x, float y) { return y; }"
         "float f(int x, int y) { return 1.0; } void main() { float x = f(1, 1); }", NULL},
        {"void f(out int a) { a = 1; } void main() { float x; f(x); }", NULL},
        {"void f(inout int a) { a = 1; } void main() { float x = 0.0; f(x); }",
         "no matching overload"},
        {"struct A { float x; }; struct B { float x; }; float f(A a) { return a.x; }"
         "void main() { float x = f(B(1.0)); }", "no matching overload"},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[512];
        GLSL_GCN_LINK_INPUT in = {0};
        GLSL_GCN_PROGRAM_OUT prog = {0};
        snprintf(source, sizeof(source), "#version 150\n%s", cases[i].source);
        in.VsSource = "#version 150\nvoid main() { gl_Position = vec4(0.0); }";
        in.FsSource = source;
        int linked = GlslGcnLinkProgram(&in, &prog);
        int pass = cases[i].error ? !linked && strstr(prog.ErrorLog, cases[i].error) : linked;
        if (!pass)
            fprintf(stderr, "user overload case %u: link=%d '%s'\n", i, linked, prog.ErrorLog);
        GlslGcnFreeProgram(&prog);
        CHECK("user_overload", pass, cases[i].source);
    }
    g_pass_count++;
}

static void test_function_declarations(void)
{
    static const struct { const char *source, *error; } cases[] = {
        {"float f(float a) { return a; } float f(float b) { return b; }",
         "multiple definitions of function 'f'"},
        {"float f(float a); int f(float a);", "conflicting declaration of function 'f'"},
        {"void f(float a); void f(out float a);", "conflicting declaration of function 'f'"},
        {"void f(const in float a); void f(in float a);", "conflicting declaration of function 'f'"},
        {"void f(out const float a);", "const parameter must be input-only"},
        {"void f(float a, void);", "void must be the only parameter"},
        {"void f(void a);", "void must be the only parameter"},
        {"float f(float a); float f(float); float f(in float x) { return x; }"
         "float f(int x) { return float(x); } void g(void) {}",
         NULL},
        {"struct A { float x; }; struct B { float x; }; void f(A a) {} void f(B b) {}",
         NULL},
        {"void f(float a,float b,float c,float d,float e,float f,float g,float h,float i,"
         "float j,float k,float l,float m,float n,float o,float p,float q);",
         "too many parameters"},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[512], log[256];
        snprintf(source, sizeof(source), "#version 150\n%s", cases[i].source);
        int valid = GlslGcnValidateShaderSyntax(source, 1, log, sizeof(log));
        int pass = cases[i].error ? !valid && strstr(log, cases[i].error) : valid;
        if (!pass)
        {
            fprintf(stderr, "function declaration case %u: compile=%d '%s'\n", i, valid, log);
            g_fail_count++;
            return;
        }
    }
    g_pass_count++;
}

static void test_codegen_integer_wrap(void)
{
    static const char *const expressions[] = {
        "(2147483647 + 2) - (-2147483647 - 1)",
        "((-2147483647 - 1) - 2147483647)",
        "(1073741824 * 4) + 1",
        "-(-2147483647 - 1) - (-2147483647 - 1) + 1",
        "(0x7fffffffu + 2u) - 0x80000000u",
    };
    for (unsigned i = 0; i < sizeof(expressions) / sizeof(expressions[0]); ++i)
    {
        char source[512];
        GLSL_GCN_LINK_INPUT in = {0};
        GLSL_GCN_PROGRAM_OUT prog = {0};
        snprintf(source, sizeof(source),
                 "#version 150\nout vec4 c; void main() { vec2 v = vec2(0.0,1.0); c = vec4(v[%s]); }",
                 expressions[i]);
        in.VsSource = "#version 150\nvoid main() { gl_Position = vec4(0.0); }";
        in.FsSource = source;
        int linked = GlslGcnLinkProgram(&in, &prog);
        if (!linked)
            fprintf(stderr, "integer wrap case %u: %s\n", i, prog.ErrorLog);
        GlslGcnFreeProgram(&prog);
        CHECK("codegen_integer_wrap", linked, expressions[i]);
    }
    g_pass_count++;
}

static void test_lvalue_swizzles(void)
{
    static const struct { const char *body, *error; } cases[] = {
        {"v.xx = vec2(0.0);", "duplicate component in lvalue swizzle"},
        {"set(outValue.xx);", "duplicate component in lvalue swizzle"},
        {"v.yx[2] = 0.0;", "constant vector index out of bounds"},
        {"v.wzyx.xy = vec2(0.0); v.yx[0] = 0.0; v.wy[i] += 1.0; v.wzyx = v;"
         "c = v.xxxx;", NULL},
        {"vec4 a[2]; a[i] = v; a[i].wy[i] += 1.0; c = a[i];", NULL},
        {"mat2 a[2]; a[i] = mat2(1.0); a[i][i] += vec2(1.0); a[i][i][i] = 0.0;", NULL},
        {"mat2 m = mat2(1.0); m[2] = vec2(0.0);", "constant matrix column out of bounds"},
        {"mat2 m = mat2(1.0); c.xy = m[2];", "constant matrix column out of bounds"},
        {"vec4 a[2]; a[-1] = v;", "constant array index out of bounds"},
        {"c.x = v[4u];", "constant vector index out of bounds"},
        {"c.x = v[true];", "subscript must be a scalar integer"},
        {"v[ivec2(i)] = 0.0;", "subscript must be a scalar integer"},
        {"c.x = v[uint(i)];", NULL},
        {"Entry a[2]; a[i].v[i].yx[i] = 1.0;", NULL},
        {"c = texture(image[0], vec2(0.0));", "cannot index a non-array sampler"},
        {"c = texture(images[2147483647], vec2(0.0));", "constant array index out of bounds"},
        {"c = texture(images[true], vec2(0.0));", "subscript must be a scalar integer"},
        {"c = texture(images[i], vec2(0.0));", "sampler array index must be a compile-time constant"},
        {"c = texture(images[1u], vec2(0.0));", NULL},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char source[512];
        GLSL_GCN_LINK_INPUT in = {0};
        GLSL_GCN_PROGRAM_OUT prog = {0};
        snprintf(source, sizeof(source),
                 "#version 150\nuniform int i;uniform sampler2D image,images[2];"
                 "out vec4 c;struct Entry{vec2 v[2];int guard;};"
                 "void set(out vec2 d){d=vec2(1.0);}"
                 "void main(){vec4 v=vec4(1.0),outValue=v;c=v;%s}", cases[i].body);
        in.VsSource = "#version 150\nvoid main(){gl_Position=vec4(0.0);}";
        in.FsSource = source;
        int linked = GlslGcnLinkProgram(&in, &prog);
        int correct = cases[i].error ? !linked && strstr(prog.ErrorLog, cases[i].error) : linked;
        GlslGcnFreeProgram(&prog);
        CHECK("lvalue_swizzles", correct, cases[i].body);
    }
    g_pass_count++;
}

static void test_shift_operand_shapes(void)
{
    const char *name = "shift_operand_shapes";
    GLSL_GCN_LINK_INPUT in = {0};
    GLSL_GCN_PROGRAM_OUT prog = {0};
    in.VsSource = "#version 150\nvoid main() { gl_Position = vec4(0.0); }";
    in.FsSource = "#version 150\nout vec4 c; void main() { c = vec4(1 >> uvec2(1u)); }";
    CHECK(name, !GlslGcnLinkProgram(&in, &prog) && strstr(prog.ErrorLog, "shift requires integer"),
          "scalar shifted by a vector was accepted");
    GlslGcnFreeProgram(&prog);
    in.FsSource = "#version 150\nout vec4 c; void main() { c = vec4(ivec4(8) << true); }";
    CHECK(name, !GlslGcnLinkProgram(&in, &prog) && strstr(prog.ErrorLog, "shift requires integer"),
          "boolean shift count was accepted");
    GlslGcnFreeProgram(&prog);
    g_pass_count++;
}

static void test_array_constructor_size(void)
{
    static const struct
    {
        const char *source;
        const char *error;
    } cases[] = {
        {"#version 150\nvoid main() { int a[2] = int[2](1); }",
         "array constructor argument count"},
        {"#version 150\nvoid main() { int a[1] = int[1](1,2); }",
         "array constructor argument count"},
        {"#version 150\nvoid main() { int a[] = int[](); }",
         "array constructor argument count"},
        {"#version 150\nvoid main() { int n = 1; int a[1] = int[n](1); }",
         "invalid array constructor size"},
        {"#version 150\nvoid main() { int a[2] = int[1<<1](1,2); int b[] = int[](3,4); }",
         NULL}
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char log[256];
        int ok = GlslGcnValidateShaderSyntax(cases[i].source, 0, log, sizeof(log));
        if (cases[i].error ? ok || !strstr(log, cases[i].error) : !ok || log[0])
        {
            fprintf(stderr, "FAIL [array_constructor_size/%zu]: unexpected compile result: %d '%s'\n", i, ok, log);
            g_fail_count++;
            return;
        }
    }
    g_pass_count++;
}

static void test_switch_labels(void)
{
    static const struct
    {
        const char *source;
        const char *error;
    } cases[] = {
        {"#version 150\nvoid main() { int n = 1; switch (n) { case n: break; } }",
         "cannot evaluate case label"},
        {"#version 150\nvoid main() { switch (2) { case 2: break; case 1+1: break; } }",
         "duplicate case label"},
        {"#version 150\nvoid main() { switch (2) { default: break; default: break; } }",
         "duplicate default label"},
        {"#version 150\nvoid main() { switch (2) { case 2: break; case (1 << 2) & 3: break; } }",
         NULL},
        {"#version 150\nvoid main() { switch (-2) { case -2: break; case -4 >> 1u: break; } }",
         "duplicate case label"},
        {"#version 150\nvoid main() { switch (1u) { case 1u: break; case 0xffffffffu >> 31: break; } }",
         "duplicate case label"},
        {"#version 150\nvoid main() { switch (2u) { case 0x7fffffffu: break; case 0xffffffffu / 2u: break; } }",
         "duplicate case label"},
        {"#version 150\nvoid main() { switch (1) { case -2147483647-1: break; case 2147483647+1: break; } }",
         "duplicate case label"},
        {"#version 150\nvoid main() { switch (1) { case -2147483647-1: break;"
         " case (-2147483647-1)/-1: break; } }", "duplicate case label"},
        {"#version 150\nvoid main() { switch (1) { case 1: break; case (9 % 4) ^ (~0 & 0): break; } }",
         "duplicate case label"},
        {"#version 150\nvoid main() { switch (1) { case 1 << 32: break; } }",
         "cannot evaluate case label"},
        {"#version 150\nvoid main() { switch (1) { case 1 / 0: break; } }",
         "cannot evaluate case label"},
        {"#version 150\nvoid main() { switch (1) { int n = 0; case 1: break; } }",
         "statement before the first switch label"},
        {"#version 150\nvoid main() { switch (1) { case 1: break; default: } }",
         "expected a statement after the final switch label"},
        {"#version 150\nvoid main() { switch (1) {} switch (2) { case 1: default: case 2: ; } }",
         NULL},
        {"#version 150\nvoid main() { switch (2) { case 1+1: switch (2) {"
         " case 2: break; default: break; } default: break; } }", NULL}
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char log[256];
        int ok = GlslGcnValidateShaderSyntax(cases[i].source, 0, log, sizeof(log));
        if (cases[i].error ? ok || !strstr(log, cases[i].error) : !ok || log[0])
        {
            fprintf(stderr, "FAIL [switch_labels/%zu]: unexpected compile result: %d '%s'\n", i, ok, log);
            g_fail_count++;
            return;
        }
    }
    g_pass_count++;
}

static void test_discard_stage(void)
{
    const char *source = "#version 150\nvoid helper() { if (true) discard; }";
    const char *inactive = "#version 150\nvoid helper() {\n#if 0\n discard;\n#endif\n}";
    char vertex[256], fragment[256], disabled[256];
    int valid_vertex = GlslGcnValidateShaderSyntax(source, 0, vertex, sizeof(vertex));
    int valid_fragment = GlslGcnValidateShaderSyntax(source, 1, fragment, sizeof(fragment));
    int valid_disabled = GlslGcnValidateShaderSyntax(inactive, 0, disabled, sizeof(disabled));
    if (valid_vertex || !strstr(vertex, "discard is only valid in fragment shaders") ||
        !valid_fragment || fragment[0] || !valid_disabled || disabled[0])
    {
        fprintf(stderr, "FAIL [discard_stage]: vertex=%d '%s', fragment=%d '%s', disabled=%d '%s'\n",
                valid_vertex, vertex, valid_fragment, fragment, valid_disabled, disabled);
        g_fail_count++;
        return;
    }
    g_pass_count++;
}

int main(void)
{
    test_core330_mvp_color();
    test_core330_textured_quad();
    test_core330_all_samplers();
    test_buffer_samplers();
    test_vertex_image_sampling();
    test_sampler1d(0);
    test_sampler1d(1);
    test_sampler_cube();
    test_shadow_sampling_operands();
    test_core330_ubo_std140();
    test_core330_control_flow();
    test_core330_discard_derivs();
    test_core330_mrt_depth_builtins();
    test_frag_output_bindings();
    test_packed_mrt0();
    test_core330_interp_multislot();
    test_core330_vertex_instance_id();
    test_core330_math_matrix_bits();
    test_compat120_legacy();
    test_compat120_fragdata_shadow();
    test_wined3d_style();
    test_core330_iface_and_structs();
    test_core330_dynamic_indexing();
    test_preprocessor_edge_cases();
    test_preprocessor_defined_token();
    test_preprocessor_bitwise();
    test_core330_unsigned_octal();
    test_negative_cases();
    test_shader_syntax();
    test_main_signature();
    test_jump_statements();
    test_discard_stage();
    test_switch_labels();
    test_array_constructor_size();
    test_shift_operand_shapes();
    test_caller_locals_are_not_visible();
    test_initializer_scope();
    test_control_flow_scope();
    test_control_flow_types();
    test_return_types();
    test_user_overload_resolution();
    test_function_declarations();
    test_codegen_integer_wrap();
    test_lvalue_swizzles();

    printf("\n=== test_glsl_gcn summary: %d passed, %d failed ===\n",
           g_pass_count, g_fail_count);
    return (g_fail_count == 0) ? 0 : 1;
}
