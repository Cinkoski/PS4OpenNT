# GPU memory residency plan

## Goal

Complete physical VRAM residency, eviction and restoration without data loss, runaway latency or unsafe warmboot transitions.

## Work

1. Freeze one coherent `dxgkrnl`, `dxgmms2`, miniport and UMD candidate and record all hashes.
2. Qualify CPU and write-combining copy paths with byte-for-byte victim verification.
3. Qualify the SDMA-private recovery path only after accounting for existing fences, GFX and SDMA1 traffic.
4. Record `submission_residency_pin`, barrier and ownership details for every failed batch.
5. Measure animation gaps under Chrome, Steam and DWM load, separating transfer cost from render/Present latency.
6. Exercise cancellation, reset, TDR and newer-fence rejection in host tests before console qualification.

## Acceptance

All pressure probes report complete data, `samples=0 lost=0` for the capture stream where applicable, no device reset from a recoverable refusal, bounded restoration time, and a documented fallback when SDMA isolation is not proven safe.

