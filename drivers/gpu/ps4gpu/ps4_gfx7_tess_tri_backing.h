/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Resident storage and lifetime for the private tri probe
 */

#pragma once

typedef struct _PS4_GFX7_TESS_TRI_BACKING
{
    PS4_GPU_ALLOC Bo;
    ULONGLONG FactorMc, ZpassMc, RtvMc, IbMc, Fence;
    ULONG FactorDwords, OffchipParam;
    PS4_GFX7_STAGE Ls, Hs, Ds;
    BOOLEAN GpuReferenced;
} PS4_GFX7_TESS_TRI_BACKING;

#define PS4_TESS_TRI_IB_BYTES 16384UL

/* CIK geometry from ac_get_hs_info / si_emit_spi_ge_ring_state in Mesa 24.3. */
static __inline NTSTATUS
Ps4Gfx7PrepareTessTriBacking(PPS4_GMC7_STATE Gmc, ULONG FactorDwords, ULONG OffchipParam,
                           ULONG LsRsrc2, PS4_GFX7_TESS_TRI_BACKING *Backing)
{
    static const ULONG LsCode[] = {0xbf810000};
    static const ULONG HsCode[] = {
        0x360402ff, 0x00001fff, 0x7da40480, 0xbf88000b,
        0x7e0402ff, 0x80000000, 0xe0704000, 0x05000200,
        0x7e0402f2, 0x7e0602f2, 0x7e0802f2, 0x7e0a02f2,
        0xe0784004, 0x05000200, 0xbf8c0f70, 0xbf810000,
    };
    static const ULONG DsCode[] = {
        0x060000f1, 0x060202f1, 0x7e0402f0, 0x7e0602f2,
        0xf80008cf, 0x03020100, 0xbf810000,
    };
    const ULONGLONG Align = 1ULL << 19, Limit = 1ULL << 40;
    const ULONG Blocks = OffchipParam & 0x1ffUL;
    const ULONG BlockBytes = (8192UL * 4UL) >> ((OffchipParam >> 9) & 3UL);
    PS4_GFX7_TESS_TRI_BACKING Out = {0};
    ULONG FactorOffset, CodeOffset, ZpassOffset, RtvOffset, Bytes;
    NTSTATUS Status;
    PUCHAR Cpu;
    ULONGLONG Mc;

    if (!Gmc || !Backing || Backing->Bo.Size || FactorDwords < 5UL ||
        FactorDwords > 0xffffUL || !Blocks || (OffchipParam & ~0x7ffUL) ||
        (LsRsrc2 & ~0xff80UL))
        return STATUS_INVALID_PARAMETER;

    FactorOffset = Blocks * BlockBytes;
    CodeOffset = (FactorOffset + FactorDwords * 4UL + 255UL) & ~255UL;
    ZpassOffset = CodeOffset + 3UL * 256UL;
    RtvOffset = ZpassOffset + ((sizeof(PS4_3D_OCCLUSION_RESULT) + 255UL) & ~255UL);
    Bytes = RtvOffset + 8UL * 256UL + PS4_TESS_TRI_IB_BYTES;

    Status = Ps4Gmc7VramAlloc(Gmc, Bytes, Align, TRUE, &Out.Bo);
    if (!NT_SUCCESS(Status))
        return Status;
    Mc = Out.Bo.GpuMcAddr;
    Cpu = Out.Bo.CpuVa;
    if (!Cpu || !Mc || (Mc & (Align - 1ULL)) || Out.Bo.Size < Bytes ||
        Out.Bo.Size > Limit || Mc > Limit - Out.Bo.Size)
    {
        Ps4Gmc7VramFree(Gmc, &Out.Bo);
        return STATUS_INVALID_ADDRESS;
    }

    RtlCopyMemory(Cpu + CodeOffset, LsCode, sizeof(LsCode));
    RtlCopyMemory(Cpu + CodeOffset + 256UL, HsCode, sizeof(HsCode));
    RtlCopyMemory(Cpu + CodeOffset + 512UL, DsCode, sizeof(DsCode));
    RtlZeroMemory(Cpu + ZpassOffset, sizeof(PS4_3D_OCCLUSION_RESULT));
    Out.FactorMc = Mc + FactorOffset;
    Out.FactorDwords = FactorDwords;
    Out.OffchipParam = OffchipParam;
    Out.ZpassMc = Mc + ZpassOffset;
    Out.RtvMc = Mc + RtvOffset;
    Out.IbMc = Out.RtvMc + 8ULL * 256ULL;
    Out.Ls.Address = Mc + CodeOffset;
    Out.Ls.Rsrc1 = 0x002c0000UL;
    Out.Ls.Rsrc2 = LsRsrc2;
    Out.Hs.Address = Out.Ls.Address + 256ULL;
    Out.Hs.Rsrc1 = 0x002c0041UL;
    Out.Hs.Rsrc2 = 0x88UL;
    Out.Ds.Address = Out.Ls.Address + 512ULL;
    Out.Ds.Rsrc1 = 0x022c0000UL;
    Out.Ds.Rsrc2 = 0x80UL;
    *Backing = Out;
    return STATUS_SUCCESS;
}

static __inline NTSTATUS
Ps4Gfx7PrepareLiverpoolTessTriBacking(PPS4_GMC7_STATE Gmc, ULONG ShaderEngines,
                                    PS4_GFX7_TESS_TRI_BACKING *Backing)
{
    if (ShaderEngines != 2UL)
        return STATUS_NOT_SUPPORTED;

    /* CIK other than Hawaii: 127 blocks per SE, 8192 DWORD granularity (encoding 0),
     * and 48 KiB of factors per SE. This specific LS/HS/DS fixture uses no LDS. */
    return Ps4Gfx7PrepareTessTriBacking(Gmc, ShaderEngines * (48UL * 1024UL / sizeof(ULONG)),
                                       ShaderEngines * 127UL, 0UL, Backing);
}

static __inline BOOLEAN
Ps4Gfx7BuildTessTriDraw(PPS4_IB_BUILDER Ib, const PS4_GFX7_TESS_TRI_BACKING *Backing)
{
    return Backing->Bo.Size && !Backing->GpuReferenced &&
           Ps4Gfx3dEmitTessTriProbe(Ib, &Backing->Ls, &Backing->Hs, &Backing->Ds,
                                  Backing->FactorMc, Backing->FactorDwords,
                                  Backing->OffchipParam, Backing->ZpassMc);
}

/* Replacement comes from a separate owner and must stay live after this IB.
 * Include its preceding off-chip region in the disjointness check. */
static __inline BOOLEAN
Ps4Gfx7EmitTessTriDetach(PPS4_IB_BUILDER Ib, const PS4_GFX7_TESS_TRI_BACKING *Backing,
                        ULONGLONG FactorMc, ULONG FactorDwords, ULONG OffchipParam)
{
    const ULONGLONG Limit = 1ULL << 40;
    const ULONGLONG OffchipBytes = (OffchipParam & 0x1ffUL) *
                                  (32768ULL >> ((OffchipParam >> 9) & 3UL));
    const ULONGLONG FactorBytes = 4ULL * FactorDwords;

    if (!Backing->Bo.Size || !OffchipBytes || (OffchipParam & ~0x7ffUL) ||
        FactorMc <= OffchipBytes || ((FactorMc - OffchipBytes) & ((1ULL << 19) - 1ULL)) ||
        !FactorDwords || FactorDwords > 0xffffUL || FactorMc > Limit - FactorBytes ||
        !(FactorMc + FactorBytes <= Backing->Bo.GpuMcAddr ||
          Backing->Bo.GpuMcAddr + Backing->Bo.Size <= FactorMc - OffchipBytes))
        return FALSE;
    if (!Ps4Gfx7EmitTessellationRings(Ib, FactorMc, FactorDwords, OffchipParam))
        return FALSE;
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_SHADER_STAGES_EN, 0UL);
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_SET_UCONFIG_REG, 1UL));
    Ps4IbWrite(Ib, (0xC242UL - PM4_SET_UCONFIG_REG_START) | (1UL << 28));
    Ps4IbWrite(Ib, 4UL); /* DI_PT_TRILIST */
    return !Ib->Overflow;
}

/* Mark before handing the IB to the submitter, including paths that time out.
 * Caller serializes ownership, flushes CPU writes before submit, and pins the
 * IB plus any external raster/PS resources for the same GPU use. */
static __inline BOOLEAN
Ps4Gfx7MarkTessTriSubmitted(PS4_GFX7_TESS_TRI_BACKING *Backing)
{
    if (!Backing->Bo.Size || Backing->GpuReferenced)
        return FALSE;
    Backing->GpuReferenced = TRUE;
    return TRUE;
}

/* Completion must be for this submission, with GPU writes visible to CPU. */
static __inline BOOLEAN
Ps4Gfx7ReadTessTriSamples(const PS4_GFX7_TESS_TRI_BACKING *Backing,
                         BOOLEAN FenceCompleted, PULONGLONG Samples)
{
    const PUCHAR Cpu = Backing->Bo.CpuVa;

    if (!Backing->GpuReferenced || !FenceCompleted)
        return FALSE;
    return Ps4Gfx7ReadZpassCount(
        (const volatile PS4_3D_OCCLUSION_RESULT *)(Cpu + (Backing->ZpassMc - Backing->Bo.GpuMcAddr)),
        Samples);
}

/* A fence alone cannot detach global ring state. DetachedAndIdle requires
 * completed retirement plus acknowledged replacement, or a proven reset. */
static __inline BOOLEAN
Ps4Gfx7ReleaseTessTriBacking(PPS4_GMC7_STATE Gmc, PS4_GFX7_TESS_TRI_BACKING *Backing,
                           BOOLEAN DetachedAndIdle)
{
    if (!Gmc || (Backing->GpuReferenced && !DetachedAndIdle))
        return FALSE;
    if (Backing->Bo.Size)
        Ps4Gmc7VramFree(Gmc, &Backing->Bo);
    RtlZeroMemory(Backing, sizeof(*Backing));
    return TRUE;
}
