/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "dxgkrnl_private.h"
#include "vidmm.h"
#include <smmintrin.h>

#if defined(__GNUC__) || defined(__clang__)
__attribute__((target("sse4.1")))
#endif
static DECLSPEC_NOINLINE VOID
DxgkpVidMmStreamWriteCombinedLines(
    _Out_writes_bytes_(Length) PUCHAR Destination,
    _In_reads_bytes_(Length) const UCHAR *Source,
    _In_ SIZE_T Length)
{
    ASSERT(Length != 0 && (Length & 63) == 0 && ((ULONG_PTR)Source & 63) == 0);
    do
    {
        /* Consume the entire WC line before moving on to the next one. */
        __m128i A = _mm_stream_load_si128((__m128i *)Source);
        __m128i B = _mm_stream_load_si128((__m128i *)(Source + 16));
        __m128i C = _mm_stream_load_si128((__m128i *)(Source + 32));
        __m128i D = _mm_stream_load_si128((__m128i *)(Source + 48));

        _mm_storeu_si128((__m128i *)Destination, A);
        _mm_storeu_si128((__m128i *)(Destination + 16), B);
        _mm_storeu_si128((__m128i *)(Destination + 32), C);
        _mm_storeu_si128((__m128i *)(Destination + 48), D);
        Source += 64;
        Destination += 64;
        Length -= 64;
    } while (Length != 0);
}

SIZE_T
DxgkpVidMmCopyFromWriteCombined(
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_reads_bytes_(Length) const VOID *Source,
    _In_ SIZE_T Length)
{
    XSTATE_SAVE XState;
    SIZE_T Streamed = 0;

    if (Length >= PAGE_SIZE && ((ULONG_PTR)Source & 63) == 0 &&
        KeGetCurrentIrql() <= APC_LEVEL &&
        ExIsProcessorFeaturePresent(PF_SSE4_1_INSTRUCTIONS_AVAILABLE) &&
        RtlGetEnabledExtendedFeatures(XSTATE_MASK_LEGACY_SSE) != 0 &&
        NT_SUCCESS(KeSaveExtendedProcessorState(XSTATE_MASK_LEGACY_SSE, &XState)))
    {
        Streamed = Length & ~(SIZE_T)63;
        DxgkpVidMmStreamWriteCombinedLines(Destination, Source, Streamed);
        KeRestoreExtendedProcessorState(&XState);
        Destination = (PUCHAR)Destination + Streamed;
        Source = (const UCHAR *)Source + Streamed;
        Length -= Streamed;
    }
    if (Length != 0)
        RtlCopyMemory(Destination, Source, Length);
    return Streamed;
}
