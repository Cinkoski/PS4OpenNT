/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "dxgkrnl_private.h"
#include "vidmm.h"

SIZE_T
DxgkpVidMmCopyFromWriteCombined(
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_reads_bytes_(Length) const VOID *Source,
    _In_ SIZE_T Length)
{
    RtlCopyMemory(Destination, Source, Length);
    return 0;
}
