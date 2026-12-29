/*
 * PROJECT:     PS4 OpenNT host tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Host wavefront executor for the compiler-emitted GFX7 ISA subset
 */

#ifndef PS4_GCN2_SEMANTIC_VM_H
#define PS4_GCN2_SEMANTIC_VM_H

#include <stdint.h>
#include <stddef.h>

#define GCN2_SEM_MAX_LANES    64u
#define GCN2_SEM_MAX_VGPRS    256u
#define GCN2_SEM_MAX_SGPRS    104u
#define GCN2_SEM_MAX_EXPORTS  64u
#define GCN2_SEM_MAX_STEPS    1000000u
#define GCN2_SEM_LDS_BYTES    65536u
#define GCN2_SEM_MAX_REGIONS  16u
#define GCN2_SEM_MAX_MESSAGES 64u
/* Where the PC sees Code[0]. The low half wraps inside a large shader. */
#define GCN2_SEM_CODE_BASE    UINT64_C(0x12fffff800)
#define GCN2_SEM_SCRATCH_BASE UINT64_C(0x7612340000)

typedef struct _GCN2_SEM_REGION
{
    uint64_t Base;
    uint8_t *Data;
    size_t Size;
    int Writable;
} GCN2_SEM_REGION;

typedef struct _GCN2_SEM_VM
{
    const uint32_t *Code;
    uint32_t CodeDwords;
    uint32_t Pc;
    uint32_t Steps;
    uint64_t Exec;
    uint64_t Vcc;
    uint32_t M0;
    int Scc;
    uint32_t Sgprs[GCN2_SEM_MAX_SGPRS];
    uint32_t Vgprs[GCN2_SEM_MAX_VGPRS][GCN2_SEM_MAX_LANES];
    uint32_t Exports[GCN2_SEM_MAX_EXPORTS][GCN2_SEM_MAX_LANES][4];
    uint64_t ExportExec[GCN2_SEM_MAX_EXPORTS];
    uint8_t ExportMask[GCN2_SEM_MAX_EXPORTS];
    uint32_t InterpPlane[GCN2_SEM_MAX_EXPORTS][4][3][GCN2_SEM_MAX_LANES];
    GCN2_SEM_REGION Regions[GCN2_SEM_MAX_REGIONS];
    uint32_t RegionCount;
    uint8_t Lds[GCN2_SEM_LDS_BYTES];
    uint32_t InstructionCounts[16][256];
    uint32_t Messages[GCN2_SEM_MAX_MESSAGES]; /* S_SENDMSG immediates in order */
    uint64_t MessageExec[GCN2_SEM_MAX_MESSAGES];
    uint32_t MessageCount;
    char Error[256];
    int Ended;
    /* Gcn2SemRun returns after an S_BARRIER with AtBarrier set, so that a test can
     * run the other waves of the thread group and then call it again. */
    int StopAtBarrier, AtBarrier;
    /* Scratch memory of the wave: see Gcn2SemSetScratch. */
    uint8_t *Scratch;
    uint32_t ScratchBytes, ScratchWaveOffset, ScratchWaveSgpr, ScratchTableSgpr, ScratchTableOffset;
    uint32_t ScratchDesc[4], ScratchTable[2];
} GCN2_SEM_VM;

void Gcn2SemInit(GCN2_SEM_VM *Vm, const uint32_t *Code, uint32_t CodeDwords,
                 uint64_t ExecMask);
int Gcn2SemMapMemory(GCN2_SEM_VM *Vm, uint64_t Base, void *Data, size_t Size,
                     int Writable);
void Gcn2SemSetLaneVgpr(GCN2_SEM_VM *Vm, uint32_t Vgpr, uint32_t Lane,
                        uint32_t Value);
void Gcn2SemSetInterpPlane(GCN2_SEM_VM *Vm, uint32_t Attribute,
                           uint32_t Component, uint32_t Vertex,
                           uint32_t Lane, uint32_t Value);
void Gcn2SemSetSgprs(GCN2_SEM_VM *Vm, uint32_t Base,
                     const uint32_t *Values, uint32_t Count);
/*
 * Gives the wave Bytes of scratch memory at WaveOffset in the scratch ring. At
 * the start of the program SGPR WaveSgpr receives the offset, and the 16 bytes
 * at TableOffset from the pointer in s[TableSgpr:TableSgpr+1] read as the V#.
 * Every access to the ring outside the part of the wave fails.
 */
void Gcn2SemSetScratch(GCN2_SEM_VM *Vm, uint8_t *Data, uint32_t Bytes, uint32_t WaveOffset,
                       uint32_t WaveSgpr, uint32_t TableSgpr, uint32_t TableOffset);
int Gcn2SemRun(GCN2_SEM_VM *Vm);
const char *Gcn2SemError(const GCN2_SEM_VM *Vm);

#endif
