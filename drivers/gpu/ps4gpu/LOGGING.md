# PS4 GPU logging

The miniport defaults to minimal logging. `C:\Windows\ps4gpu.log` retains
boot milestones, actual errors (including timeouts, ownership and
quarantine), and test results. The direct PS4 UART carries only milestones
and errors. KD (`IHVVIDEO`) is a fallback when a milestone/error cannot
reach UART, or when a probe result cannot write at the current IRQL or
with APCs disabled. No normal GPU log line is sent to all three sinks.

The default boot milestones are `LiberNT PS4 GPU AddDevice`, `Phase 2/3 ready`,
`QueryStart ready`, and `StartScanout ok`. `Phase 2/3 ready` also
gives the final GPU clock and whether the clock unlock succeeded, as
`SCLK=<MHz> MHz (unlocked=<0|1>)`. `WDDM VSync source=` is a
source-transition message at `DISPATCH_LEVEL`, so it uses KD only. The file also
retains the timed SDMA/GFX self-tests and GFX3D render/compute smoke tests,
including shader/CP/writeback evidence from the failure-only constant-store
probe. Results from explicitly enabled probes remain in the file: for
example `VidMm direct WC startup probe result=`, `VIDMM_DIRECT_WC`,
`VIDMM_RAM_TIMING`, and the VidMm SDMA qualification and retirement results.
A successful `warm restart MEC quiesce` is a result; a failed quiesce is an
error and reaches UART when available.

To include bring-up details, diagnostic snapshots and intermediate probe
progress during qualification, set this persistent service parameter before
starting the adapter (normally before rebooting):

```cmd
reg add HKLM\SYSTEM\CurrentControlSet\Services\ps4gpu\Parameters /v VerboseLogging /t REG_DWORD /d 1 /f
```

The miniport reads it before its first AddDevice message. A missing value or
`0` leaves tracing off. Set it to `0` or delete it before the next start to
return to minimal logging. The setting does not arm a GPU probe. Extra trace
lines go to the file, or to KD where the file cannot be written at the
current IRQL; they do not go to the direct UART.
